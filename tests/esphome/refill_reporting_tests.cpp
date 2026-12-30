#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <string>

// Match native entity state on reconnect. Invalidating a binary state
// clears its availability but leaves the old value in the backing field.
template<typename T>
struct Entity {
  T state{};
  bool valid = false;
  bool has_state() const { return valid; }
  void publish_state(T value) { state = value; valid = true; }
  void invalidate_state() { valid = false; }
};

struct Entities {
  Entity<std::string> state, outcome, reason;
  Entity<bool> requested, overdue;
  Entity<float> seconds;

  void read(const CycleFake &f) {
    f.cycle.publish(state, outcome);
    f.watch.publish(requested, overdue, reason, seconds);
  }
};

static void a_client_sees_current_flags_and_only_supported_countdowns() {
  CycleFake f;
  Entities view;
  f.idle();
  f.observe(65);
  view.read(f);
  assert(view.state.state == "idle" && view.outcome.state == "unknown");
  assert(!view.requested.valid && !view.overdue.valid && view.reason.state == "unknown");
  assert(std::isnan(view.seconds.state));
  f.sample(0, 50, 39);
  f.hold(0, 45000);
  view.read(f);
  assert(view.requested.valid && view.requested.state && view.overdue.valid && !view.overdue.state);
  assert(view.seconds.state == 75 && view.reason.state == "awaiting_start");
  f.observe(NAN);
  f.hold(0, 140000);
  view.read(f);
  assert(view.requested.valid && view.requested.state && !view.overdue.valid);
  assert(std::isnan(view.seconds.state));
  f.observe(41);
  view.read(f);
  assert(view.seconds.state == 75 && view.overdue.valid && !view.overdue.state);
  f.hold(0, 75000);
  f.sample(NAN);
  view.read(f);
  assert(view.state.state == "unknown" && view.requested.state && view.overdue.state);
  assert(view.seconds.state == 0 && view.reason.state == "failed_to_start");
}

static void a_break_restarts_proof_of_running_without_clearing_the_alarm() {
  CycleFake f;
  f.idle();
  f.observe(40);
  f.hold(0, 120000);
  f.start();
  f.engage();
  f.hold(40, 8000);
  assert(f.result().sustained && f.watch.result().overdue == true);
  f.observe(NAN);
  f.hold(40, 5000);
  f.observe(50);
  f.hold(40, 14950);
  assert(f.watch.result().overdue == true);
  f.sample(40);
  Entities view;
  view.read(f);
  assert(view.state.state == "running" && view.outcome.state == "in_progress");
  assert(view.requested.state && view.overdue.valid && !view.overdue.state);
  assert(view.reason.state == "none" && std::isnan(view.seconds.state));
}

int main() {
  a_client_sees_current_flags_and_only_supported_countdowns();
  a_break_restarts_proof_of_running_without_clearing_the_alarm();
  std::puts("Refill supervision reporting passed");
}
