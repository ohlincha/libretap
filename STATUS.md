Done (2026-12-11): LibreTap 0.1.22: logic analyser (board detected as 1209:3020 "LogicAnalyzer"; Logic view with Run/Stop,
  Single, Auto/Normal/Immediate, 10 µs-100 ms, zoom/pan, pulse readout, names, per-channel summary; captures in recordings,
  CSV/VCD, LibreTapCLI logic, simulated board). 15/15 tests; real board: immediate + Auto captures OK. The board's firmware
  reports each capture ~2.1 s after arming (its LED loop), so the live view refreshes about every 2 s.
In progress: -
Blocked: -
Next: XP VM + caesium for Tick 0.9.6; later: voltage side for the board (MicroPython swap), protocol decoders, faster refresh
  (own firmware build without the 2 s poll).
