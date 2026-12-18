#include "ns2_pro2_codec.h"

#include <algorithm>
#include <array>
#include <cwchar>
#include <vector>

#ifdef __linux__
#include <openssl/evp.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace switch2con {
namespace {

constexpr std::size_t kWritePrefixSize = 0x21;
constexpr std::size_t kVibrationPayloadSize = 0x2a;
constexpr std::size_t kResponsePrefixSize = 0x0e;
constexpr std::size_t kMaxResponseDataSize = 0x78;

constexpr std::array<std::uint8_t, 16> kLtkKeyB1{
    0x5C, 0xF6, 0xEE, 0x79, 0x2C, 0xDF, 0x05, 0xE1,
    0xBA, 0x2B, 0x63, 0x25, 0xC4, 0x1A, 0x5F, 0x10};

constexpr std::array<std::uint8_t, 12> kPro2FirmwareInfo{
    0x02, 0x01, 0x04, 0x02, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03, 0x00};

constexpr std::array<std::uint8_t, 29> kCommand1103{
    0x01, 0x20, 0x03, 0x00, 0x00, 0x0a, 0xe8, 0x1c, 0x3b, 0x79,
    0x7d, 0x8b, 0x3a, 0x0a, 0xe8, 0x9c, 0x42, 0x58, 0xa0, 0x0b,
    0x42, 0x0a, 0xe8, 0x9c, 0x41, 0x58, 0xa0, 0x0b, 0x41};

// Virtual SPI flash data and block table derived from
// zhantss/ESP32-BLE5-NSController-Emulator
// (https://github.com/zhantss/ESP32-BLE5-NSController-Emulator), main/src/ns2_codec.c.
// Copyright (c) 2024 Tss <zhantss@hotmail.com>
// Licensed under the MIT License (see THIRD_PARTY_NOTICES.md).
constexpr std::array<std::uint8_t, 37> kFlash013000{
    0x01, 0x00, 0x48, 0x45, 0x4A, 0x37, 0x31, 0x30, 0x30, 0x31,
    0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x00, 0x00, 0x7E, 0x05,
    0x69, 0x20, 0x01, 0x06, 0x01, 0x23, 0x23, 0x23, 0x63, 0xB9,
    0x7A, 0xE6, 0xE6, 0xE6, 0x32, 0x32, 0x32};
constexpr std::array<std::uint8_t, 16> kFlash013040{
    0x3B, 0xE0, 0xD3, 0x41, 0xC6, 0x60, 0x6A, 0xBC,
    0x4D, 0xD7, 0xA2, 0xBB, 0x71, 0x1E, 0xDD, 0x37};
constexpr std::array<std::uint8_t, 40> kFlash013080{
    0x01, 0xAD, 0xD9, 0x9A, 0x55, 0x56, 0x65, 0xA0, 0x00, 0x0A,
    0xA0, 0x00, 0x0A, 0xE2, 0x20, 0x0E, 0xE2, 0x20, 0x0E, 0x9A,
    0xAD, 0xD9, 0x9A, 0xAD, 0xD9, 0x0A, 0xA5, 0x50, 0x0A, 0xA5,
    0x50, 0x2F, 0xF6, 0x62, 0x2F, 0xF6, 0x62, 0x0A, 0xFF, 0xFF};
constexpr std::array<std::uint8_t, 9> kFlash0130A8{0xB3, 0x67, 0x83, 0x2E, 0x66, 0x5E, 0x3A, 0x06, 0x5F};
constexpr std::array<std::uint8_t, 9> kFlash0130E8{0x2C, 0x08, 0x84, 0xD1, 0x65, 0x63, 0x2A, 0x26, 0x62};
constexpr std::array<std::uint8_t, 24> kFlash013100{
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xA6, 0xF2, 0x62, 0xBD,
    0xA8, 0x00, 0x08, 0x3D, 0x2F, 0xED, 0x20, 0x41};

struct MemoryBlock {
  std::uint32_t address;
  const std::uint8_t* data;
  std::size_t size;
};

constexpr std::array<MemoryBlock, 9> kMemoryBlocks{{
    {0x013000, kFlash013000.data(), kFlash013000.size()},
    {0x013040, kFlash013040.data(), kFlash013040.size()},
    {0x013060, nullptr, 0},
    {0x013080, kFlash013080.data(), kFlash013080.size()},
    {0x0130A8, kFlash0130A8.data(), kFlash0130A8.size()},
    {0x0130C0, kFlash013080.data(), kFlash013080.size()},
    {0x0130E8, kFlash0130E8.data(), kFlash0130E8.size()},
    {0x013100, kFlash013100.data(), kFlash013100.size()},
    {0x1FC040, nullptr, 0},
}};

// Switch 2 command writes on handle 0x0016 carry a variable 33-byte prefix that may
// contain non-zero status/rumble bytes; skip it unconditionally when length permits.
std::vector<std::uint8_t> strip_write_prefix(std::vector<std::uint8_t> payload) {
  if (payload.size() >= kWritePrefixSize + 4) {
    payload.erase(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(kWritePrefixSize));
  }
  return payload;
}

bool read_memory(std::uint32_t address, std::size_t length, std::vector<std::uint8_t>& out) {
  out.assign(length, 0xFF);
  bool found = false;
  const std::uint64_t start = address;
  const std::uint64_t end = start + static_cast<std::uint64_t>(length);
  for (const auto& block : kMemoryBlocks) {
    const std::uint64_t block_addr = block.address;
    if (block.size == 0) {
      found = found || (start <= block_addr && block_addr < end);
      continue;
    }
    const std::uint64_t block_end = block_addr + static_cast<std::uint64_t>(block.size);
    if (block_end <= start || block_addr >= end) {
      continue;
    }
    found = true;
    if (!block.data) {
      continue;
    }
    const std::uint64_t copy_start = std::max(start, block_addr);
    const std::uint64_t copy_end = std::min(end, block_end);
    std::copy_n(
        block.data + static_cast<std::size_t>(copy_start - block_addr),
        static_cast<std::size_t>(copy_end - copy_start),
        out.begin() + static_cast<std::ptrdiff_t>(copy_start - start));
  }
  return found;
}

template <typename T>
std::array<std::uint8_t, 16> reversed_block(const T& data, std::size_t offset) {
  std::array<std::uint8_t, 16> out{};
  for (std::size_t index = 0; index < out.size(); ++index) {
    out[index] = data[offset + out.size() - index - 1];
  }
  return out;
}

bool aes128_ecb_encrypt(
    const std::array<std::uint8_t, 16>& key,
    const std::array<std::uint8_t, 16>& in,
    std::array<std::uint8_t, 16>& out) {
#ifdef __linux__
  EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
  if (!ctx) return false;
  int len = 0;
  int final_len = 0;
  const bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_128_ecb(), nullptr, key.data(), nullptr) == 1
      && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1
      && EVP_EncryptUpdate(ctx, out.data(), &len, in.data(), static_cast<int>(in.size())) == 1
      && EVP_EncryptFinal_ex(ctx, out.data() + len, &final_len) == 1
      && len + final_len == static_cast<int>(out.size());
  EVP_CIPHER_CTX_free(ctx);
  return ok;
#elif defined(_WIN32)
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_KEY_HANDLE key_handle = nullptr;
  DWORD object_length = 0;
  DWORD result_length = 0;
  bool ok = false;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) == 0
      && BCryptSetProperty(
          algorithm,
          BCRYPT_CHAINING_MODE,
          reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_ECB)),
          static_cast<ULONG>((wcslen(BCRYPT_CHAIN_MODE_ECB) + 1) * sizeof(wchar_t)),
          0) == 0
      && BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_length), sizeof(object_length), &result_length, 0) == 0) {
    std::vector<std::uint8_t> key_object(object_length);
    if (BCryptGenerateSymmetricKey(
            algorithm,
            &key_handle,
            key_object.data(),
            object_length,
            const_cast<PUCHAR>(key.data()),
            static_cast<ULONG>(key.size()),
            0) == 0
        && BCryptEncrypt(
            key_handle,
            const_cast<PUCHAR>(in.data()),
            static_cast<ULONG>(in.size()),
            nullptr,
            nullptr,
            0,
            out.data(),
            static_cast<ULONG>(out.size()),
            &result_length,
            0) == 0
        && result_length == out.size()) {
      ok = true;
    }
  }
  if (key_handle) BCryptDestroyKey(key_handle);
  if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
  return ok;
#else
  (void)key;
  (void)in;
  (void)out;
  return false;
#endif
}

}  // namespace

void Ns2Pro2Codec::set_controller_address(std::array<std::uint8_t, 6> little_endian_address) {
  controller_address_le_ = little_endian_address;
}

void Ns2Pro2Codec::reset_pairing_state() {
  peer_address_le_.fill(0);
  ltk_.fill(0);
  pairing_info_ready_ = false;
}

void Ns2Pro2Codec::reset_feature_state() {
  feature_mask_.store(kDefaultFeatureMask, std::memory_order_relaxed);
  enabled_features_.store(kDefaultFeatureMask, std::memory_order_relaxed);
}

bool Ns2Pro2Codec::take_pairing_info(Ns2Pro2PairingInfo& out) {
  if (!pairing_info_ready_) return false;
  out.peer_address_le = peer_address_le_;
  for (std::size_t index = 0; index < ltk_.size(); ++index) {
    out.ltk_le[index] = ltk_[ltk_.size() - index - 1];
  }
  pairing_info_ready_ = false;
  return true;
}

std::vector<std::uint8_t> Ns2Pro2Codec::handle_command(const std::vector<std::uint8_t>& command) {
  const std::uint8_t cmd = command[0];
  const std::uint8_t subcmd = command[3];

  if (cmd == 0x01 && subcmd == 0x0c) return {0x61, 0x12, 0x50, 0x0d};
  if (cmd == 0x07 && subcmd == 0x01) return {0x00};
  if (cmd == 0x0c) {
    if (subcmd == 0x01) return {0, 0, 0, 0, 0x07, 0x07, 0x01, 0, 0, 0, 0, 0};
    if (subcmd >= 0x02 && subcmd <= 0x05) {
      if (command.size() >= 9) {
        const std::uint8_t arg = command[8];
        if (subcmd == 0x02) {
          feature_mask_.store(arg, std::memory_order_relaxed);
          enabled_features_.store(arg, std::memory_order_relaxed);
        } else if (subcmd == 0x04) {
          const std::uint8_t mask = feature_mask_.load(std::memory_order_relaxed);
          const std::uint8_t current = enabled_features_.load(std::memory_order_relaxed);
          enabled_features_.store(static_cast<std::uint8_t>(current | (arg & mask)), std::memory_order_relaxed);
        } else if (subcmd == 0x05) {
          const std::uint8_t current = enabled_features_.load(std::memory_order_relaxed);
          enabled_features_.store(static_cast<std::uint8_t>(current & ~arg), std::memory_order_relaxed);
        }
      }
      return {0, 0, 0, 0};
    }
  }
  if (cmd == 0x10 && subcmd == 0x01) {
    return {kPro2FirmwareInfo.begin(), kPro2FirmwareInfo.end()};
  }
  if (cmd == 0x11 && subcmd == 0x01) return {1, 0, 0, 0};
  if (cmd == 0x11 && subcmd == 0x03) return {kCommand1103.begin(), kCommand1103.end()};
  if (cmd == 0x15 && subcmd == 0x01) {
    if (command.size() >= 16) {
      std::copy_n(command.begin() + 10, peer_address_le_.size(), peer_address_le_.begin());
    }
    std::vector<std::uint8_t> out{0x01, 0x04, 0x01};
    out.insert(out.end(), controller_address_le_.begin(), controller_address_le_.end());
    return out;
  }
  if (cmd == 0x15 && subcmd == 0x04 && command.size() >= 25) {
    for (std::size_t index = 0; index < ltk_.size(); ++index) {
      ltk_[index] = command[9 + ltk_.size() - index - 1] ^ kLtkKeyB1[ltk_.size() - index - 1];
    }
    std::vector<std::uint8_t> out{0x01};
    out.insert(out.end(), kLtkKeyB1.begin(), kLtkKeyB1.end());
    return out;
  }
  if (cmd == 0x15 && subcmd == 0x02 && command.size() >= 25) {
    const auto challenge = reversed_block(command, 9);
    std::array<std::uint8_t, 16> encrypted{};
    if (!aes128_ecb_encrypt(ltk_, challenge, encrypted)) return {};
    std::vector<std::uint8_t> out{0x01};
    out.insert(out.end(), encrypted.begin(), encrypted.end());
    return out;
  }
  if (cmd == 0x15 && subcmd == 0x03) {
    pairing_info_ready_ = true;
    return {0x01};
  }
  if (cmd == 0x16 && subcmd == 0x01) return std::vector<std::uint8_t>(0x18, 0);
  if (cmd == 0x18 && subcmd == 0x01) return {0x00, 0x00, 0x40, 0xf0, 0x00, 0x00, 0x60, 0x00};
  if (cmd == 0x02 && subcmd == 0x04 && command.size() >= 16) {
    const std::size_t read_length = command[8];
    if (read_length > kMaxResponseDataSize) return {};
    const std::uint32_t address = static_cast<std::uint32_t>(command[12]) |
        (static_cast<std::uint32_t>(command[13]) << 8) |
        (static_cast<std::uint32_t>(command[14]) << 16) |
        (static_cast<std::uint32_t>(command[15]) << 24);
    std::vector<std::uint8_t> memory;
    if (!read_memory(address, read_length, memory)) return {};
    std::vector<std::uint8_t> out(command.begin() + 8, command.begin() + 16);
    out[1] = 0;
    out.insert(out.end(), memory.begin(), memory.end());
    return out;
  }
  return {};
}

std::vector<std::uint8_t> Ns2Pro2Codec::process_command(std::vector<std::uint8_t> write_payload) {
  const std::vector<std::uint8_t> command = strip_write_prefix(std::move(write_payload));
  if (command.size() < 4) {
    return {};
  }

  std::vector<std::uint8_t> data = handle_command(command);
  std::vector<std::uint8_t> response(kResponsePrefixSize, 0);
  response.insert(response.end(), command.begin(), command.begin() + 4);
  if (response[kResponsePrefixSize + 1] == 0x91) {
    response[kResponsePrefixSize + 1] = 0x01;
  }
  response.insert(response.end(), {0x10, 0x78, 0x00, 0x00});
  response.insert(response.end(), data.begin(), data.end());
  return response;
}

bool Ns2Pro2Codec::decode_vibration(const std::vector<std::uint8_t>& payload, Ns2Pro2Vibration& out) {
  if (payload.size() < kVibrationPayloadSize) return false;

  const auto motor_amplitude = [&payload](std::size_t motor_offset) {
    std::uint16_t maximum = 0;
    for (std::size_t field = motor_offset + 1; field < motor_offset + 16; field += 5) {
      std::uint64_t packed = 0;
      for (std::size_t byte = 0; byte < 5; ++byte) {
        packed |= static_cast<std::uint64_t>(payload[field + byte]) << (byte * 8);
      }
      maximum = std::max(maximum, static_cast<std::uint16_t>((packed >> 10) & 0x3ff));
      maximum = std::max(maximum, static_cast<std::uint16_t>((packed >> 30) & 0x3ff));
    }
    return static_cast<double>(maximum) / 1023.0;
  };

  out.left_motor = motor_amplitude(1);
  out.right_motor = motor_amplitude(17);
  return true;
}

}  // namespace switch2con
