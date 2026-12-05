# Sessions: fixtures and the parameter lock

- `fixtures/<version>/state.bin` is the state a released version saved; `expected.json` is the
  parameter values it must read back as. `ctest -R session_fixtures` loads every folder.
- At every release, run `gsdftest_session save-fixture session/fixtures/<version>` (from the build
  folder) and never edit or regenerate an existing fixture.
- `params.lock.json` lists every shipped parameter in order with its range. It gains rows only by
  appending; `ctest -R session_param_lock` fails if a shipped parameter is removed, reordered or re-ranged.
- Sessions carry the plugin's frozen saved identity (plugin id `com.daftsins.gsdfcoretest`, the
  `gsdfcore.format` and `gsdfcore.node.<id>` state keys): those names stay as the first release wrote
  them so that an old session still opens.
