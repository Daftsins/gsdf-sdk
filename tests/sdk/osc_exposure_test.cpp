// A Receiver says whether it listens beyond this machine, from the address it is bound to. The SDK's own check of
// "hears only this machine by default, the network when asked" used to send a datagram to the Mac's LAN address, which
// macOS's Local Network privacy blocks for any freshly built binary until someone answers a prompt: the check failed
// after rebuilds and was retried until it passed (2026-12-11). The bound address is the decision itself, every run.
#include <gsdf/osc.h>
#include <cstdio>

int main() {
  int fails = 0;
  gsdf::osc::Receiver local, open, closed;
  if (!local.open(0) || !open.open(0, true)) { std::printf("FAIL cannot open a receiver\n"); return 1; }
  if (local.listensBeyondThisMachine()) { std::printf("FAIL the default receiver listens beyond this machine\n"); ++fails; }
  if (!open.listensBeyondThisMachine()) { std::printf("FAIL a receiver opened fromNetwork listens only here\n"); ++fails; }
  if (closed.listensBeyondThisMachine()) { std::printf("FAIL a receiver that is not open listens\n"); ++fails; }
  local.open(0, true);
  if (!local.listensBeyondThisMachine()) { std::printf("FAIL reopened fromNetwork, still says local\n"); ++fails; }
  return fails ? 1 : 0;
}
