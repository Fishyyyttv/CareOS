# Relationship to Care Language and script apps

* **Care Language** (`.cl`, interpreted) orchestrates; the SDK builds compiled
  C programs. Scripts install and run them with the existing builtins
  `app_install(path, name)`, `app_run(name[, stdin])`, `app_remove(name)`
  (see `docs/native-apps.md`). That machinery is unchanged.
* **Script/package apps** (`.care` packages, CareStudio, store) run inside the
  kernel's interpreter and use desktop APIs directly. Native SDK programs run
  in ring 3 and, in ABI 1.x, have only the console, file, clock and scheduler
  calls listed in `abi.md`. A native window surface is reserved as
  `CARE_FEAT_WINDOW`; until it ships, compiled programs that need UI should
  stay console-based or save images (`care_canvas_save_ppm`).
* This SDK is a superset of the earlier `sdk/` (1.0): `care_*` names, the
  `make -C sdk APP=name` interface and `tools/stage-native.py` are unchanged.
