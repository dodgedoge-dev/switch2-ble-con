#include "ns2_pro2_codec.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

#define CHECK(expr)                                                                        \
  do {                                                                                     \
    if (!(expr)) {                                                                         \
      std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": " #expr << '\n'; \
      std::exit(1);                                                                        \
    }                                                                                      \
  } while (false)

namespace {

std::vector<std::uint8_t> with_33b_prefix(std::vector<std::uint8_t> cmd) {
  std::vector<std::uint8_t> prefixed(0x21, 0);
  prefixed[1] = 0x51;
  prefixed[2] = 0x81;
  prefixed.insert(prefixed.end(), cmd.begin(), cmd.end());
  return prefixed;
}

}  // namespace

int main() {
  switch2con::Ns2Pro2Codec codec;
  codec.set_controller_address({0x01, 0x00, 0x00, 0x00, 0x00, 0x02});

  // 1. 0x10/0x91 command with non-zero 33-byte prefix
  {
    const auto response = codec.process_command(with_33b_prefix({0x10, 0x91, 0x01, 0x01, 0, 0, 0, 0}));
    CHECK(response.size() == 22 + 12);
    CHECK(response[14] == 0x10);
    CHECK(response[15] == 0x01);  // 0x91 normalized to 0x01
    CHECK(response[16] == 0x01);
    CHECK(response[17] == 0x01);
    CHECK(response[22] == 0x02 && response[23] == 0x01);
  }

  // 2. Startup final command 0x18/0x01
  {
    const auto response = codec.process_command(with_33b_prefix({0x18, 0x91, 0x01, 0x01}));
    CHECK(response.size() == 22 + 8);
    CHECK(response[14] == 0x18);
    CHECK(response[15] == 0x01);
    CHECK(response[16] == 0x01);
    CHECK(response[17] == 0x01);
  }

  // 3. Virtual SPI Flash read (0x02/0x04 at 0x013000)
  {
    std::vector<std::uint8_t> cmd(16, 0);
    cmd[0] = 0x02;
    cmd[1] = 0x91;
    cmd[3] = 0x04;
    cmd[8] = 0x25;  // 37 bytes
    cmd[12] = 0x00;
    cmd[13] = 0x30;
    cmd[14] = 0x01;
    cmd[15] = 0x00;
    const auto response = codec.process_command(with_33b_prefix(cmd));
    CHECK(response.size() == 22 + 8 + 37);
    // VID/PID inside flash 0x013000 at offset 18..21: 7E 05 69 20
    CHECK(response[30 + 18] == 0x7E);
    CHECK(response[30 + 19] == 0x05);
    CHECK(response[30 + 20] == 0x69);
    CHECK(response[30 + 21] == 0x20);
  }

  // 4. Custom pairing sequence 0x15/0x01 -> 0x04 -> 0x02 -> 0x03
  {
    std::vector<std::uint8_t> p1(16, 0);
    p1[0] = 0x15;
    p1[1] = 0x91;
    p1[3] = 0x01;
    p1[10] = 0x02;
    p1[11] = 0x00;
    p1[12] = 0x00;
    p1[13] = 0x00;
    p1[14] = 0x00;
    p1[15] = 0x02;
    const auto r1 = codec.process_command(with_33b_prefix(p1));
    CHECK(r1.size() == 22 + 9);
    CHECK(r1[22] == 0x01 && r1[23] == 0x04 && r1[24] == 0x01);
    CHECK(r1[25] == 0x01 && r1[30] == 0x02);

    std::vector<std::uint8_t> p4(25, 0);
    p4[0] = 0x15;
    p4[3] = 0x04;
    const auto r4 = codec.process_command(with_33b_prefix(p4));
    CHECK(r4.size() == 22 + 17);
    CHECK(r4[22] == 0x01);

    std::vector<std::uint8_t> p2(25, 0x11);
    p2[0] = 0x15;
    p2[1] = 0x00;
    p2[2] = 0x00;
    p2[3] = 0x02;
    const auto r2 = codec.process_command(with_33b_prefix(p2));
    CHECK(r2.size() == 22 + 17);
    CHECK(r2[22] == 0x01);

    switch2con::Ns2Pro2PairingInfo info{};
    CHECK(!codec.take_pairing_info(info));

    const auto r3 = codec.process_command(with_33b_prefix({0x15, 0x00, 0x00, 0x03}));
    CHECK(r3.size() == 22 + 1);
    CHECK(r3[22] == 0x01);
    CHECK(codec.take_pairing_info(info));
    CHECK((info.peer_address_le == std::array<std::uint8_t, 6>{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}));
    // With zeroed seed in p4, g_ltk[i] = kLtkKeyB1[15 - i], so ltk_le[i] = kLtkKeyB1[i]
    CHECK(info.ltk_le[0] == 0x5C && info.ltk_le[15] == 0x10);
  }

  // 5. HD Rumble 2 decode
  {
    std::vector<std::uint8_t> vibration(42, 0);
    vibration[1] = 0x50;
    vibration[3] = 0x08;   // left amp_0 = 2
    vibration[17] = 0x50;
    vibration[21] = 0xC0;  // right amp_1 = 3
    switch2con::Ns2Pro2Vibration decoded;
    CHECK(switch2con::Ns2Pro2Codec::decode_vibration(vibration, decoded));
    CHECK(decoded.left_motor == 2.0 / 1023.0);
    CHECK(decoded.right_motor == 3.0 / 1023.0);
    CHECK(!switch2con::Ns2Pro2Codec::decode_vibration(std::vector<std::uint8_t>(41, 0), decoded));
  }

  // 6. Feature tracking (0x0c/0x02, 0x04, 0x05) and NFC probe (0x01/0x0c)
  {
    const auto nfc = codec.process_command(with_33b_prefix({0x01, 0x91, 0x01, 0x0c}));
    CHECK(nfc.size() == 22 + 4);
    CHECK(nfc[22] == 0x61 && nfc[23] == 0x12 && nfc[24] == 0x50 && nfc[25] == 0x0d);

    std::vector<std::uint8_t> f_set(9, 0);
    f_set[0] = 0x0c;
    f_set[1] = 0x91;
    f_set[3] = 0x02;
    f_set[8] = 0x2F;
    const auto r_set = codec.process_command(with_33b_prefix(f_set));
    CHECK(r_set.size() == 22 + 4);
    CHECK(codec.feature_mask() == 0x2F);
    CHECK(codec.enabled_features() == 0x2F);

    std::vector<std::uint8_t> f_dis(9, 0);
    f_dis[0] = 0x0c;
    f_dis[1] = 0x91;
    f_dis[3] = 0x05;
    f_dis[8] = switch2con::kFeatureRumble | switch2con::kFeatureImu;
    (void)codec.process_command(with_33b_prefix(f_dis));
    CHECK(codec.enabled_features() == 0x0B);

    std::vector<std::uint8_t> f_en(9, 0);
    f_en[0] = 0x0c;
    f_en[1] = 0x91;
    f_en[3] = 0x04;
    f_en[8] = switch2con::kFeatureImu | switch2con::kFeatureMagnetometer;  // 0x80 masked out
    (void)codec.process_command(with_33b_prefix(f_en));
    CHECK(codec.enabled_features() == 0x0F);

    codec.reset_feature_state();
    CHECK(codec.enabled_features() == switch2con::kDefaultFeatureMask);
  }

  return 0;
}
