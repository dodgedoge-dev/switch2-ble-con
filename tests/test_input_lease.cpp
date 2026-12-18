#include "input_lease.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>

#define CHECK(expr)                                                                        \
  do {                                                                                     \
    if (!(expr)) {                                                                         \
      std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": " #expr << '\n'; \
      std::exit(1);                                                                        \
    }                                                                                      \
  } while (false)

int main() {
  // 1. Validation boundaries
  CHECK(!switch2con::is_valid_lease_ms(49));
  CHECK(switch2con::is_valid_lease_ms(50));
  CHECK(switch2con::is_valid_lease_ms(600));
  CHECK(!switch2con::is_valid_lease_ms(601));

  bool threw = false;
  try {
    (void)switch2con::parse_optional_lease_ms(nlohmann::json{{"leaseMs", 49}});
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);

  threw = false;
  try {
    (void)switch2con::parse_optional_lease_ms(nlohmann::json{{"leaseMs", 150.5}});
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);

  CHECK(switch2con::parse_optional_lease_ms(nlohmann::json{{"leaseMs", 150}}) == 150);

  // 2. Expiration callback fires and updates snapshot
  std::atomic<int> expire_count{0};
  switch2con::InputLeaseManager mgr([&expire_count]() { expire_count.fetch_add(1); });

  switch2con::ControllerInput active_input;
  active_input.set(S2C_BTN_A, true);

  mgr.update(active_input, 60, "test");
  auto snap1 = mgr.snapshot_json();
  CHECK(snap1["active"] == true);
  CHECK(snap1["durationMs"] == 60);

  std::this_thread::sleep_for(std::chrono::milliseconds(160));
  CHECK(expire_count.load() == 1);
  CHECK(mgr.is_expiration_current());
  auto snap2 = mgr.snapshot_json();
  CHECK(snap2["active"] == false);
  CHECK(snap2["expirationCount"] == 1);

  // 2b. Subsequent update or clear invalidates stale expiration flag
  mgr.update(active_input, 100, "test-2");
  CHECK(!mgr.is_expiration_current());
  mgr.clear();
  CHECK(!mgr.is_expiration_current());

  // 3. Neutral input cancels an active lease
  mgr.update(active_input, 100, "test");
  CHECK(mgr.snapshot_json()["active"] == true);
  mgr.update(switch2con::idle_input(), 100, "test");
  CHECK(mgr.snapshot_json()["active"] == false);
  std::this_thread::sleep_for(std::chrono::milliseconds(160));
  CHECK(expire_count.load() == 1);

  return 0;
}
