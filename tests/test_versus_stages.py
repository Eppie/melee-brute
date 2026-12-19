"""Exercise stage callbacks in independent matches and relocated checkpoints."""

from pathlib import Path

import melee_sim as msl
import numpy as np


DATA = Path(__file__).resolve().parents[1] / "data"


def test_venom_background_joints_survive_animation_and_restore():
    """The seven background joints and frame cursor must coexist on 64-bit hosts."""
    config = msl.MatchConfig(
        stage=msl.Stage.VENOM, seed=671513, playback_spawn=True,
        players=(msl.PlayerConfig(msl.Character.FOX), msl.PlayerConfig(msl.Character.MARTH)),
    )
    with msl.EnvBatch(2, length=2, action_format="raw", data_dir=DATA) as game:
        game.configure_matches([config, config])
        game.reset_all()
        # Cross the first background visibility and lighting transitions.
        for tick in range(1600):
            if tick == 600:
                game.restore(1, game.save(0))
            if tick == 1200:
                game.copy_matches_from(game, [1], [0])
            game.current_action_frame["players"][:] = 0
            resets, _ = game.step_and_reset()
            assert not resets.any()
            first, second = game.current_frame
            assert first.tobytes() == second.tobytes()
        assert np.isfinite(first["slots"]["pos_y"][:2]).all()
