# Active work

- Finish the 22 additional Versus stages on the [experimental branch](https://github.com/Eppie/melee-brute/tree/versus-stages).
  Reproduce Brinstar, Mute City and Venom crashes with the branch's
  `python -m tools.validation.versus_stages 6 10 22`. Check moving platforms,
  hazards and random state against Dolphin, then test reset, copy, save
  and restore. Preserve Big Blue on the tas branch and the existing seeded
  six-stage draw when integrating the verified changes into the generator.

- Public release: decide licensing/attribution for original and imported code.
- Review remote branches and GitHub's LFS archive setting before changing visibility.
- Solver and build validation: list the code the supported rules cannot reach, then raise what the
  generated tapes cover with purpose-built controllers; then fewer positions in exact mode. Plan in
  [performance/SOLVER.md](performance/SOLVER.md).

The gameplay rewrite and Git history cleanup are tabled at the user's request.
Do not resume either or delete remote branches without new instructions.
