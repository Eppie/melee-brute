"""Stress Versus stages with two copies of one seeded Fox vs Marth match."""

import argparse
from multiprocessing import get_context
from pathlib import Path
import os
import sys

import numpy as np

import melee_sim as sim


def trial(stage, seed, frames):
    players = (sim.PlayerConfig(1), sim.PlayerConfig(18))
    config = sim.MatchConfig(
        seed=seed, stage=stage, players=players, stocks=99, max_frame=100000,
        ucf_cardinals_1_0_enabled=False, playback_spawn=True,
        stadium_transformations=stage == 3,
    )
    rng = np.random.default_rng(seed)
    with sim.EnvBatch(
        2, length=2, num_players=2, action_format="raw",
        ucf_cardinals_1_0_enabled=False,
    ) as game:
        game.configure_matches([config, config])
        game.reset_all()
        for i in range(frames):
            if i in (10, 160, 567, 1160, 1535, 2230, 3003, 4702, 7000, 9020):
                if i % 2:
                    game.copy_matches_from(game, [1], [0])
                else:
                    game.restore(1, game.save(0))
            pads = game.current_action_frame["players"]
            if i < 123:
                pads[:] = 0
            else:
                if (i - 123) % 7 == 0:
                    sticks = rng.integers(-85, 86, size=(4, 2))
                    buttons = rng.choice([0, 0, 1024, 256, 512, 32, 16], size=2)
                for axis, name in enumerate(("main_x", "main_y", "c_x", "c_y")):
                    pads[name][:, :2] = sticks[axis] if axis < 2 or i % 3 == 0 else 0
                pads["buttons"][:, :2] = buttons if i % 7 == 0 else 0
            resets, _ = game.step_and_reset()
            if resets.any():
                raise RuntimeError(f"unexpected reset at step {i}")
            state = game.current_frame
            if state[0].tobytes() != state[1].tobytes():
                raise RuntimeError(f"copies differ at step {i}")
            if i % 100 == 0:
                for field in ("pos_x", "pos_y", "percent"):
                    if not np.isfinite(state[0]["slots"][field]).all():
                        raise RuntimeError(f"nonfinite {field} at step {i}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stages", nargs="*", type=int, help="external stage IDs")
    parser.add_argument("--seed", default=671513, type=int)
    parser.add_argument("--frames", default=28680, type=int)
    args = parser.parse_args()
    if not 1 <= args.frames <= 100000:
        parser.error("expected 1 to 100000 frames")
    os.environ.setdefault("MSL_CORE_LIBRARY", str(
        Path(__file__).resolve().parents[2] / "build/melee_core/python-release/libmelee_core.so"
    ))
    stages = [sim.Stage(s) for s in args.stages] or list(sim.Stage)
    # Run each stage in a separate process so a native crash still leaves
    # a useful report for the remaining stages. Use a fresh runtime per trial.
    ctx = get_context("spawn")
    failures = []
    for stage in stages:
        process = ctx.Process(target=trial, args=(int(stage), args.seed, args.frames))
        process.start()
        process.join(timeout=180)
        if process.is_alive():
            process.kill()
            process.join()
        if process.exitcode:
            failures.append(stage.name)
        result = f"exit {process.exitcode}" if process.exitcode else "OK"
        print(f"{int(stage):2} {stage.name:24} {result}", flush=True)
    print(f"{len(stages) - len(failures)}/{len(stages)} completed")
    return int(bool(failures))


if __name__ == "__main__":
    sys.exit(main())
