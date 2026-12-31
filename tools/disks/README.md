# Example disks
`mkdisk.py` makes the setup floppy `JETSETUP.IMG` and the FreeDOS hard disks `FD_500M.IMG` and `FD_2G.IMG` in `build/disks/out`.
It needs Python 3 and nothing else.

1. Put these two downloads into `tools/disks/dl` (not part of this repository):
   - `FD14-LiteUSB.zip`: FreeDOS 1.4 LiteUSB, from www.freedos.org
   - `mTCP_2026-12-23.zip`: the mTCP programs, from www.brutman.com/mTCP
2. Build MicroWeb and the DOS tools. Their folders `MicroWeb` and `JetMEM-DOS-Tools` are expected next to this repository, or set
   `JET_MICROWEB` and `JET_DOSTOOLS`.
3. `python tools/disks/mkdisk.py`

`files` goes to the disks as it is. `SETUP.TXT` is the README of the setup floppy. The program `JETSETUP.EXE` is in `drivers/JETCD`.
