Done (2026-12-11): Logic analyser in LibreTap (branch logic-analyser): board detected (1209:3020 / "LogicAnalyzer"), Logic view
  (Run/Stop, Single, Auto/Normal/Immediate, 10 µs-100 ms, zoom/pan, pulse readout, names, per-channel summary), captures in
  recordings (kind logic, FORMAT.md), CSV/VCD, LibreTapCLI logic (direct or via the window), simulated board in the demo.
  Unit + GUI tests pass (15/15 on beryllium); screenshot app/docs/logic-light.png. Tick 0.9.6 / LibreTap 0.1.21 earlier.
In progress: -
Blocked: real-board test of the logic view (board unplugged during the first probe). Not released yet.
Next: real-board run (LibreTapCLI logic --now / --trigger 1, GUI Run), then release 0.1.22; XP VM + caesium for Tick 0.9.6;
  later: a voltage side for the board (MicroPython firmware swap), protocol decoders (UART/SPI/I2C).
