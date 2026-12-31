# Helping

Reports and changes are welcome.

**Never put anything of the game here**: no `ago.exe`, no files or pictures from it, no recompiled code (`fgo-game.dll`,
`libfgo-game.so`, the C that `fgo-recomp` writes), no decompiled code, no saves, and no links to any of it. That is also so for
issues. Reports and requests about the arcade's network, cards, payments or the protection of the cabinet are closed.

## A problem

Say which system, graphics card and driver, what you did, and what happened. The folder of the session's logs opens from the
launcher; `stderr.txt` is the useful one. Look at it before you send it: it can hold paths with your name.

## A change

Pull requests go to the branch **`dev`**, and start from it.

| Branch | What |
| --- | --- |
| `dev` | Where the work happens. Every push is built and tested |
| `beta` | What players on the Beta channel get: a push to it publishes the next `-beta.N` |
| `main` | The last stable version |

1. Build it as in [docs/BUILDING.md](docs/BUILDING.md), and run the tests.
2. New code is in Rust, with a test. When a C or C++ module is replaced, keep the old one and let a test run both side by side
   (`tests/*_compare.*`); `src/runtime-rs/README.md` lists what is done.
3. Say in the pull request what was measured or tried in the game, and on which PC.

Your change is given under the licence of the project, GPL version 3 with the permission in [THIRD-PARTY.md](THIRD-PARTY.md).
