from __future__ import annotations

from pathlib import Path
from types import SimpleNamespace

import melee_sim as msl
import numpy as np
import pytest
from melee_sim import _native, dtypes

ROOT = Path(__file__).resolve().parents[1]


def test_envbatch_constructs_three_and_four_player_teams(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    for count in (3, 4):
        with msl.EnvBatch(batch_size=2, length=4, num_players=count) as env:
            for character in msl.Character:
                env.configure_matches([msl.MatchConfig(
                    players=tuple(msl.PlayerConfig(character, team_id=t, start_percent=p)
                                  for t, p in zip((0, 1, 1, 0)[:count], (0, 37, 100, 62))),
                    stocks=1, is_teams=True)] * 2)
                env.reset_all()
                assert np.all(env.current_frame["num_players"] == count)
                assert np.all(env.current_frame["slots"]["present"].sum(axis=1) == count)
                for row in env.current_frame:
                    slots = row['slots'][row['slots']['present'] != 0]
                    slots = slots[np.argsort(slots['source_player'])]
                    np.testing.assert_array_equal(slots['percent'], (0, 37, 100, 62)[:count])
                    np.testing.assert_array_equal(slots['stocks'], 1)
                env.step()
                assert np.all(env.current_frame["frame_id"] == -122)


@pytest.mark.parametrize("viewpoint", range(4))
def test_followers_pair_with_their_leaders_in_teams(monkeypatch, viewpoint: int) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    ics, fox = msl.Character.ICE_CLIMBERS, msl.Character.FOX
    with msl.EnvBatch(batch_size=1, length=4, num_players=4) as env:
        env.configure_matches([msl.MatchConfig(
            players=tuple(msl.PlayerConfig(c, team_id=t)
                          for c, t in ((ics, 0), (fox, 0), (ics, 1), (fox, 1))),
            is_teams=True, viewpoint_player=viewpoint)])
        env.reset_all()
        row = env.current_frame[0]
        assert row["slots"][0]["source_player"] == viewpoint
        assert sorted(row["slots"]["team_relation"]) == [0, 1, 2, 2]
        for slot, follower in zip(row["slots"], row["followers"]):
            if slot["char_id"] == ics:
                # Nana's own fighter kind; the rest is her leader's.
                assert (follower["present"], follower["char_id"]) == (1, 11)
                for field in ("source_player", "team_relation", "team_id", "stocks"):
                    assert follower[field] == slot[field], field
            else:
                assert not follower.tobytes().strip(b"\0")


def test_peach_pull_throw_reserves_runtime_items(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=64, length=128, num_players=4) as env:
        env.configure_matches([msl.MatchConfig(
            stage=tuple(msl.Stage)[i % len(msl.Stage)], seed=i,
            players=tuple(msl.PlayerConfig(msl.Character.PEACH, team_id=t)
                          for t in (0, 1, 1, 0)),
            is_teams=True, friendly_fire=True) for i in range(env.batch_size)])
        env.reset_all()
        peak_items = 0
        for tick in range(8000):
            if env.t == env.length:
                env.reset_cursor()
            action = env.controller_action_view[env.t]["players"]
            action["main_stick_y"] = 0.0 if tick % 80 < 40 else 0.5
            action["buttons"]["B"] = tick % 80 < 20
            action["buttons"]["A"] = 40 <= tick % 80 < 60
            env.step_and_reset()
            peak_items = max(peak_items, int(env.current_frame["items"]["exists"].sum(axis=1).max()))
        # The old JObj reserve failed near frame 300; the old item-object
        # reserve failed near 6500 even after enlarging only the JObj pool.
        assert peak_items == 15


def test_python_wire_layout_matches_public_c_api() -> None:
    assert msl.abi_version() == 2
    assert msl.native_library_path().is_file()
    assert dtypes.controller_input_dtype().itemsize == 112
    assert dtypes.input_dtype().itemsize == 32
    assert dtypes.match_config_dtype().itemsize == 52
    assert dtypes.gamestate_dtype().itemsize == 1240
    assert dtypes.gamestate_player_dtype().itemsize == 60
    assert dtypes.gamestate_player_dtype().fields["hitlag_left"][1] == 56
    assert dtypes.gamestate_stage_dtype().itemsize == 24
    assert dtypes.gamestate_stage_dtype().fields["whispy"][1] == 20
    assert dtypes.gamestate_stage_dtype().fields["stadium_phase"][1] == 21
    assert dtypes.gamestate_stage_dtype().fields["stadium_type"][1] == 22
    assert dtypes.terminal_dtype().itemsize == 16

    buffers = msl.Buffers.empty(length=2, batch_size=3)
    players = buffers.controller_action_view["players"]
    assert np.all(players["main_stick_x"] == 0.5)
    assert np.all(players["main_stick_y"] == 0.5)


def test_item_hits_identify_a_reflected_laser(monkeypatch) -> None:
    """One R press leaves the projectile alive and changes its victim."""
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    m = msl.MatchConfig(
        stage=msl.Stage.FINAL_DESTINATION,
        seed=172,
        players=(msl.PlayerConfig(msl.Character.FALCO), msl.PlayerConfig(msl.Character.MARTH)),
    )
    with msl.EnvBatch(batch_size=2, length=220, action_format="raw") as env:
        env.configure_matches([m, m])
        hits = env.record_item_hits()
        assert hits.shape == (2, 4)
        assert hits is env.record_item_hits()
        env.reset_all()
        actions = env.raw_action_view["players"]
        actions["buttons"][140, :, 0] = 512
        actions["buttons"][184, 1, 1] = 32
        actions["r"][184, 1, 1] = 140
        for tick in range(209):
            env.step()
            if tick == 183:
                items = env.current_frame["items"]
                laser = items[(items["exists"] != 0) & (items["type"] == 55)]
                assert laser["spawn_id"].tolist() == [1, 1]
                assert laser["owner"].tolist() == [0, 0]
            if tick == 184:
                assert hits["valid"].sum() == 1
                assert hits[0, 1].tolist() == (1, 55, 0, 1)
                assert env.current_frame[1]["slots"][1]["action_id"] == 182
            elif tick == 208:
                # The item has disappeared from the observation on impact.
                assert not env.current_frame[1]["items"]["exists"].any()
                assert hits["valid"].sum() == 1
                assert hits[1, 0].tolist() == (1, 55, 1, 1)
            else:
                assert not hits["valid"].any()
        env.reset_all()
        assert not hits["valid"].any()


def test_playback_spawn_first_collision(monkeypatch) -> None:
    """Slippi Playback resets both positions before the first collision.

    In the normal VS start an airborne probe leaves the sweep ten units
    lower and the first movement takes two substeps. Exercise both modes
    in the same batch, then swap them on reset. Captured in Dolphin with
    Slippi resync disabled on Yoshi's Story.
    """
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=14) as env:
        for normal, playback in ((0, 1), (1, 0)):
            env.configure_matches([
                msl.MatchConfig(
                    stage=msl.Stage.YOSHIS_STORY, seed=875002,
                    players=(msl.PlayerConfig(msl.Character.PIKACHU),
                             msl.PlayerConfig(msl.Character.SAMUS)),
                    playback_spawn=i == playback,
                ) for i in range(2)
            ])
            env.reset_all()
            for tick in range(1, 13):
                env.step()
                y = env.current_frame["slots"]["pos_y"][:, :2]
                if tick == 5:
                    assert y[playback, 0] == np.float32(26.634939193725586)
                    assert y[normal, 0] == np.float32(26.63494110107422)
                elif tick == 10:
                    assert y[playback, 1] == np.float32(28.044919967651367)
                    assert y[normal, 1] == np.float32(28.044921875)
                else:
                    np.testing.assert_array_equal(y[0], y[1])


def test_parallel_stadium_modes(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=3, length=64, action_format="raw") as env:
        env.configure_matches([
            msl.MatchConfig(stage=msl.Stage.POKEMON_STADIUM, seed=seed, stadium_transformations=live)
            for seed, live in ((1, True), (1, False), (12, True))
        ])
        env.reset_all()
        np.testing.assert_array_equal(env.current_frame["stage"]["stadium_type"], [5, 0, 5])
        for _ in range(4800):
            if env.t == env.length:
                env.reset_cursor()
            env.step()
        stage = env.current_frame["stage"]
        assert not stage["stadium_phase"].any()
        assert stage["stadium_type"][1] == 0
        assert set(stage["stadium_type"][[0, 2]]) <= {3, 4, 6, 9}
        env.configure_match(stage=msl.Stage.BATTLEFIELD, env_ids=[0])
        env.reset_matches([0])
        assert not env.current_frame["stage"]["stadium_type"][0]
        assert env.current_frame["stage"]["stadium_type"][2] != 0


def test_big_blue_flyer_and_car_motion_survive_restore(monkeypatch) -> None:
    """Run Fox off the Flyer onto a car while Falcon rides the Flyer."""
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    config = msl.MatchConfig(
        stage=msl.Stage.BIG_BLUE,
        players=(msl.PlayerConfig(msl.Character.FALCON),
                 msl.PlayerConfig(msl.Character.FOX)),
        seed=322776, playback_spawn=True, ucf_cardinals_1_0_enabled=False,
    )
    # Native Slippi post-frame coordinates, with no playback resync.
    # The car pitches independently, then leaves the screen with Fox.
    positions = {
        -40: ((-41.25, 44.297813), (41.25, 37.49221)),
        0: ((-41.25, 43.18553), (83.57028, -21.463324)),
        348: ((-44.70841, 64.44467), (79.383385, 28.4089)),
        533: ((-42.99908, 42.848164), (83.96665, -19.686913)),
        1128: ((26.94259, 47.01243), (129.2591, -0.73644155)),
    }
    with msl.EnvBatch(batch_size=2, length=2, action_format="raw",
                      ucf_cardinals_1_0_enabled=False) as env:
        env.configure_matches([config, config])
        env.reset_all()
        for frame in range(-122, 1501):
            pads = env.current_action_frame["players"]
            pads[:] = 0
            if -37 <= frame < -12:
                pads[0, 1]["main_x"] = 80
            env.step_and_reset()
            if frame == 178:
                assert env.current_frame[0].tobytes() != env.current_frame[1].tobytes()
                env.restore(1, env.save(0))
            if frame > 178:
                assert env.current_frame[0].tobytes() == env.current_frame[1].tobytes()
            if frame in positions:
                p = env.current_frame[0]["slots"][:2]
                xy = np.column_stack((p["pos_x"], p["pos_y"]))
                np.testing.assert_array_equal(xy, np.asarray(positions[frame], dtype=np.float32))
        np.testing.assert_array_equal(env.current_frame[0]["slots"]["stocks"][:2], [4, 3])
        env.reset_all()
        assert np.all(env.current_frame["frame_id"] == -123)


@pytest.mark.parametrize("version", [None, 1])
def test_incompatible_native_abi_is_rejected_before_binding(monkeypatch, version) -> None:
    class VersionFunction:
        def __call__(self) -> int:
            return version

    fake = SimpleNamespace()
    if version is not None:
        fake.msl_api_abi_version = VersionFunction()
    monkeypatch.setattr(_native.ctypes, "CDLL", lambda path: fake)
    monkeypatch.setattr(_native, "_library_path", lambda: Path("/old/libmelee_core.so"))
    _native.library.cache_clear()
    try:
        with pytest.raises(_native.NativeError, match="ABI"):
            _native.library()
    finally:
        _native.library.cache_clear()


def test_whispy_observes_live_wind_and_clears_on_reset(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    wind = msl.WhispyBlowDirection
    assert (int(wind.NONE), int(wind.LEFT), int(wind.RIGHT)) == (0, 1, 2)
    with msl.EnvBatch(batch_size=2, length=128) as env:
        env.configure_matches([
            msl.MatchConfig(stage=msl.Stage.DREAM_LAND_N64, seed=1),
            msl.MatchConfig(stage=msl.Stage.FINAL_DESTINATION, seed=1),
        ])
        env.reset_all()
        assert np.all(env.current_frame["stage"]["whispy"] == wind.NONE)
        for _ in range(4000):
            if env.t == env.length:
                env.reset_cursor()
            env.step()
            directions = env.current_frame["stage"]["whispy"].copy()
            assert directions[1] == wind.NONE
            if directions[0] != wind.NONE:
                break
        else:
            pytest.fail("Whispy never started blowing")
        assert directions[0] in (wind.LEFT, wind.RIGHT)
        env.observe()
        np.testing.assert_array_equal(env.current_frame["stage"]["whispy"], directions)
        env.configure_match(stage=msl.Stage.FINAL_DESTINATION, env_ids=[0])
        env.reset_matches([0])
        assert np.all(env.current_frame["stage"]["whispy"] == wind.NONE)


@pytest.mark.parametrize("characters", [
    (msl.Character.YOSHI, msl.Character.BOWSER),
    (msl.Character.NESS, msl.Character.LINK),
    (msl.Character.YOUNG_LINK, msl.Character.SAMUS),
    (msl.Character.MEWTWO, msl.Character.FOX),
    (msl.Character.GAMEWATCH, msl.Character.FOX),
    (msl.Character.GAMEWATCH, msl.Character.MEWTWO),
])
def test_character_articles_restore_at_another_batch_index(monkeypatch, characters) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=128, num_players=4) as env:
        for stage in msl.Stage:
            config = msl.MatchConfig(stage=stage, is_teams=True, players=tuple(
                msl.PlayerConfig(character, team_id=team)
                for character, team in zip(
                    characters * 2,
                    (0, 1, 1, 0))))
            env.configure_matches([config, config])
            env.reset_all()

            def step(special=False):
                if env.t == env.length:
                    env.reset_cursor()
                actions = env.controller_action_view[env.t]["players"]
                actions["buttons"] = 0
                actions["main_stick_x"] = 0.5
                actions["main_stick_y"] = 0.5
                if special:
                    actions["buttons"]["B"] = True
                    actions["main_stick_y"][:, ::2] = 1.0
                env.step()

            for _ in range(150):
                step()
            for _ in range(30):
                step(special=True)
            assert np.any(env.current_frame[0]["items"]["exists"])
            saved = env.save(0)
            for _ in range(64):
                step()
            expected = env.current_frame[0].tobytes()
            env.restore(1, saved)
            for _ in range(64):
                step()
            assert env.current_frame[1].tobytes() == expected


ITEM_MEWTWO_SHADOW_BALL = 112


def test_mewtwo_held_shadow_ball_restores_at_another_batch_index(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=128) as env:
        config = msl.MatchConfig(
            stage=msl.Stage.FINAL_DESTINATION,
            players=(msl.PlayerConfig(msl.Character.MEWTWO),
                     msl.PlayerConfig(msl.Character.FOX)))
        env.configure_matches([config, config])
        env.reset_all()

        def step(b=False):
            if env.t == env.length:
                env.reset_cursor()
            actions = env.controller_action_view[env.t]["players"]
            actions["buttons"] = 0
            actions["main_stick_x"] = 0.5
            actions["main_stick_y"] = 0.5
            actions["buttons"]["B"] = b
            env.step()

        def held_ball(index):
            items = env.current_frame[index]["items"]
            ball = items[(items["exists"] != 0) & (items["type"] == ITEM_MEWTWO_SHADOW_BALL)]
            return ball[ball["state"] == 0]

        def thrown_ball(index):
            items = env.current_frame[index]["items"]
            ball = items[(items["exists"] != 0) & (items["type"] == ITEM_MEWTWO_SHADOW_BALL)]
            return ball[(ball["state"] >= 1) & (ball["state"] <= 8)]

        for _ in range(150):
            step()
        # Tap B to start charging; Mewtwo keeps charging until B is tapped again.
        step(b=True)
        for _ in range(40):
            step()
        assert len(held_ball(0)) == 1
        saved = env.save(0)

        def fox_percent(index):
            slots = env.current_frame[index]["slots"]
            return float(slots["percent"][slots["source_player"] == 1][0])

        def fire_and_observe(index):
            step(b=True)
            thrown = False
            for _ in range(90):
                step()
                thrown |= len(thrown_ball(index)) == 1
            assert thrown
            return fox_percent(index)

        for _ in range(64):
            step()
        expected = env.current_frame[0].tobytes()
        expected_percent = fire_and_observe(0)
        assert expected_percent > 0
        expected_after_throw = env.current_frame[0].tobytes()

        env.restore(1, saved)
        for i in range(64):
            step()
            if i == 0:
                assert len(held_ball(1)) == 1
        assert env.current_frame[1].tobytes() == expected
        assert fire_and_observe(1) == expected_percent
        assert env.current_frame[1].tobytes() == expected_after_throw


def test_doubles_continues_until_entire_team_is_eliminated(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=1, length=128, num_players=4) as env:
        env.configure_matches([msl.MatchConfig(
            stage=msl.Stage.FINAL_DESTINATION,
            players=tuple(msl.PlayerConfig(msl.Character.FOX, team_id=t)
                          for t in (0, 1, 1, 0)), is_teams=True)])
        env.reset_all()
        first_elimination = None
        for tick in range(10000):
            if env.t == env.length:
                env.reset_cursor()
            actions = env.controller_action_view[env.t]["players"]
            actions["main_stick_x"] = 0.5
            target = 1 if first_elimination is None else 2
            actions[0, target]["main_stick_x"] = 1.0
            _, terminal = env.step_and_reset()
            slots = env.current_frame["slots"][0]
            stocks = slots["stocks"][np.argsort(slots["source_player"])]
            if stocks[1] == 0 and first_elimination is None:
                first_elimination = tick
            if terminal["done"][0]:
                assert stocks[1] == stocks[2] == 0
                assert stocks[0] == stocks[3] == 4
                assert terminal["alive_team_count"][0] == 1
                assert tick > first_elimination + 120
                break
        else:
            raise AssertionError("scripted team stockout never completed")


def test_supported_character_and_stage_enums() -> None:
    assert [int(character) for character in msl.Character] == [
        1,
        16,
        24,
        2,
        3,
        25,
        14,
        5,
        7,
        9,
        10,
        12,
        23,
        4,
        13,
        8,
        6,
        20,
        15,
        17,
        0,
        21,
        18,
        26,
        19,
        22,
    ]
    assert [int(stage) for stage in msl.Stage] == [
        *range(2, 21), *range(22, 26), *range(27, 33),
    ]


def test_envbatch_controller_step_and_arbitrary_restore(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=4) as env:
        neutral = msl.neutral_controller((env.length, env.batch_size))
        msl.write_controller(env.controller_action_view, neutral, player=0)
        msl.write_controller(env.controller_action_view, neutral, player=1)

        env.reset_all()
        assert np.array_equal(env.current_frame["frame_id"], [-123, -123])
        state = env.save(0)
        env.step()
        expected = env.current_frame[0].copy()

        env.restore(1, state)
        env.observe()
        assert env.current_frame[1]["frame_id"] == -123
        env.step()
        assert env.current_frame[1].tobytes() == expected.tobytes()
        assert np.all(env.done_at(1) == 0)


def test_envbatch_checkpoint_rolls_back_in_place(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=8) as env:
        neutral = msl.neutral_controller((env.length, env.batch_size))
        msl.write_controller(env.controller_action_view, neutral, player=0)
        msl.write_controller(env.controller_action_view, neutral, player=1)
        env.reset_all()
        root = env.checkpoint(0)
        assert env.changed_pages(0, root).size == 0

        def play(frames: int) -> bytes:
            env.reset_cursor()
            env.observe()
            for _ in range(frames):
                env.step()
            return env.current_frame[0].tobytes()

        expected = play(3)
        pages = env.changed_pages(0, root)
        assert 0 < pages.size < root.nbytes // (4 * 4096)

        env.rollback(0, root)
        assert env.changed_pages(0, root).size == 0
        assert play(3) == expected

        # A partial rollback restores exactly the listed pages.
        env.rollback(0, root, pages=pages)
        assert env.changed_pages(0, root).size == 0
        node = env.checkpoint(0, out=root.copy(), pages=pages)
        assert play(3) == expected
        env.rollback(0, node, pages=pages)
        assert env.changed_pages(0, root).size == 0

        with np.testing.assert_raises(RuntimeError):
            env.rollback(1, root)
        with np.testing.assert_raises(RuntimeError):
            env.rollback(0, root[:-1])


def test_match_config_preserves_per_environment_values(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=1) as env:
        for percent in (-1, 101, 12.5, float('nan')):
            with np.testing.assert_raises(ValueError):
                env.configure_match(config=msl.MatchConfig(players=(
                    msl.PlayerConfig(msl.Character.FOX, start_percent=percent),
                    msl.PlayerConfig(msl.Character.FOX))))
        env.configure_matches(
            [
                msl.MatchConfig(stage=msl.Stage.BATTLEFIELD),
                msl.MatchConfig(
                    stage=msl.Stage.YOSHIS_STORY,
                    players=(
                        msl.PlayerConfig(msl.Character.PEACH),
                        msl.PlayerConfig(msl.Character.JIGGLYPUFF),
                    ),
                    seed=99,
                ),
            ]
        )
        config = env.match_config_view
        assert config[0]["stage"] == msl.Stage.BATTLEFIELD
        assert config[1]["stage"] == msl.Stage.YOSHIS_STORY
        assert config[1]["random_seed"] == 99
        assert np.array_equal(
            config[1]["players"]["character"][:2],
            [msl.Character.PEACH, msl.Character.JIGGLYPUFF],
        )


def test_reset_cursor_carries_current_frame(monkeypatch) -> None:
    # Regression test: reset_cursor used to only rewind the ring index, so a
    # masked reset right after the wrap exposed stale slot-0 rows (from
    # reset_all) for every non-reset match.
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=4) as env:
        neutral = msl.neutral_controller((env.length, env.batch_size))
        msl.write_controller(env.controller_action_view, neutral, player=0)
        msl.write_controller(env.controller_action_view, neutral, player=1)

        env.reset_all()
        for _ in range(env.length):
            env.step()
        assert env.t == env.length
        before = env.current_frame.copy()
        assert np.all(before["frame_id"] == -123 + env.length)

        # A partial reset is valid even on the final ring slot and must only
        # touch the selected row.
        env.reset_matches([0])
        assert env.current_frame[0]["frame_id"] == -123
        assert env.current_frame[1].tobytes() == before[1].tobytes()

        patched = env.current_frame.copy()
        env.reset_cursor()
        assert env.t == 0
        assert env.current_frame.tobytes() == patched.tobytes()


def test_step_and_reset_defers_resets_one_step(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=4) as env:
        neutral = msl.neutral_controller((env.length, env.batch_size))
        msl.write_controller(env.controller_action_view, neutral, player=0)
        msl.write_controller(env.controller_action_view, neutral, player=1)
        env.configure_matches(
            [
                msl.MatchConfig(max_frame=0),
                msl.MatchConfig(),
            ]
        )
        env.reset_all()

        # Match 0 hits max_frame after 123 steps (frame_id counts up from
        # -123); the ring wraps many times along the way.
        for _ in range(123):
            is_resetting, terminal = env.step_and_reset()
        # The terminal frame itself is published before any reset happens.
        assert not is_resetting.any()
        assert terminal["done"].tolist() == [1, 0]
        assert env.current_frame[0]["frame_id"] == 0
        assert env.current_frame[1]["frame_id"] == 0

        # The following call resets match 0 (ignoring its queued action) and
        # publishes its entry frame while match 1 steps normally.
        is_resetting, terminal = env.step_and_reset()
        assert is_resetting.tolist() == [True, False]
        assert terminal["done"].tolist() == [0, 0]
        assert env.current_frame[0]["frame_id"] == -123
        assert env.current_frame[1]["frame_id"] == 1


def test_masked_step_republishes_unstepped_matches(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    with msl.EnvBatch(batch_size=2, length=4) as env:
        neutral = msl.neutral_controller((env.length, env.batch_size))
        msl.write_controller(env.controller_action_view, neutral, player=0)
        msl.write_controller(env.controller_action_view, neutral, player=1)
        env.reset_all()
        env.step()
        before = env.current_frame.copy()

        env.step(np.array([1, 0], dtype=np.uint8))
        assert env.current_frame[0]["frame_id"] == before[0]["frame_id"] + 1
        assert env.current_frame[1].tobytes() == before[1].tobytes()


def test_game_data_root_identity(monkeypatch, tmp_path) -> None:
    import os

    lib = msl._native.library()
    baseline = lib.msl_game_data_references()
    monkeypatch.chdir(ROOT)
    assert lib.msl_game_data_acquire(b"data") == 0
    try:
        alias = tmp_path / "alias"
        alias.symlink_to(ROOT / "data", target_is_directory=True)
        for root in (ROOT / "data", ROOT / "data/raw", alias, "./data/", "data/raw/"):
            assert lib.msl_game_data_acquire(os.fsencode(root)) == 0
            lib.msl_game_data_release()
        monkeypatch.chdir(tmp_path)
        assert lib.msl_game_data_acquire(b"data") == 3
        (tmp_path / "data/raw").mkdir(parents=True)
        assert lib.msl_game_data_acquire(b"data") == 3
        assert lib.msl_game_data_references() == baseline + 1
    finally:
        lib.msl_game_data_release()
    assert lib.msl_game_data_references() == baseline


def test_game_data_is_shared_across_batches_and_forks(monkeypatch, tmp_path) -> None:
    import os

    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    lib = msl._native.library()
    baseline = lib.msl_game_data_references()
    # A preload holds one reference; repeating it is a no-op.
    assert msl.preload_game_data() == (ROOT / "data").resolve()
    assert msl.preload_game_data() == (ROOT / "data").resolve()
    assert msl.game_data_loaded()
    assert lib.msl_game_data_references() == baseline + 1
    # Batches share the loaded data instead of loading their own copy.
    with msl.EnvBatch(batch_size=1, length=32) as first:
        assert lib.msl_game_data_references() == baseline + 2
        with msl.EnvBatch(batch_size=1, length=32) as second:
            assert lib.msl_game_data_references() == baseline + 3
            for env in (first, second):
                env.configure_matches([msl.MatchConfig(seed=7)])
                env.reset_all()
                for _ in range(30):
                    env.step()
            np.testing.assert_array_equal(first.current_frame, second.current_frame)
        assert lib.msl_game_data_references() == baseline + 2
    assert lib.msl_game_data_references() == baseline + 1
    # Symlinks to the loaded raw directory identify the same data.
    (tmp_path / "raw").symlink_to(ROOT / "data" / "raw")
    assert msl.preload_game_data(tmp_path) == tmp_path.resolve()
    assert lib.msl_game_data_references() == baseline + 1
    # A forked child inherits the loaded data and can build batches on it.
    pid = os.fork()
    if pid == 0:
        code = 1
        try:
            with msl.EnvBatch(batch_size=1, length=4) as env:
                env.configure_matches([msl.MatchConfig(seed=7)])
                env.reset_all()
                env.step()
                code = 0 if int(env.current_frame["frame_id"][0]) == -122 else 2
        finally:
            os._exit(code)
    _, status = os.waitpid(pid, 0)
    assert os.waitstatus_to_exitcode(status) == 0


def test_pre_frame_recording_tracks_selected_matches_and_followers(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    fox = msl.PlayerConfig(character=msl.Character.FOX)
    climbers = msl.PlayerConfig(character=msl.Character.ICE_CLIMBERS)
    with msl.EnvBatch(2, length=3, record_pre_frames=True) as env:
        env.configure_matches([msl.MatchConfig(players=(fox, fox), seed=11),
                               msl.MatchConfig(players=(climbers, fox), seed=12)])
        env.reset_all()
        first = env.replay_pre_frames.copy()
        np.testing.assert_array_equal(first["leaders"]["present"], [[1, 1, 0, 0]] * 2)
        np.testing.assert_array_equal(first["followers"]["present"], [[0, 0, 0, 0], [1, 0, 0, 0]])
        env.step(step_mask=np.array([False, True]))
        assert env.replay_pre_frames[0].tobytes() == first[0].tobytes()
        assert env.replay_pre_frames[1].tobytes() != first[1].tobytes()
        env.reset_matches([1])
        np.testing.assert_array_equal(env.replay_pre_frames, first)


def test_replay_post_frames_follow_live_matches_and_restores(monkeypatch) -> None:
    monkeypatch.setenv("MSL_DATA_DIR", str(ROOT / "data"))
    fox = msl.PlayerConfig(msl.Character.FOX)
    climbers = msl.PlayerConfig(msl.Character.ICE_CLIMBERS)
    with msl.EnvBatch(2, length=3) as env:
        env.configure_matches([msl.MatchConfig(players=(fox, fox), seed=11),
                               msl.MatchConfig(players=(climbers, fox), seed=12)])
        env.reset_all()
        saved = env.save(1)
        initial = env.replay_post_frames.copy()
        np.testing.assert_array_equal(initial["leaders"]["present"], [[1, 1, 0, 0]] * 2)
        np.testing.assert_array_equal(initial["followers"]["present"], [[0] * 4, [1, 0, 0, 0]])
        np.testing.assert_array_equal(initial["leaders"]["last_hit_by"][:, :2], [[6, 6]] * 2)
        assert initial["followers"][1, 0]["state_flags"][4] & 8
        for _ in range(130):
            env.step_and_reset(step_mask=np.array([False, True]))
        after = env.replay_post_frames.copy()
        assert after[0].tobytes() == initial[0].tobytes()
        assert after[1].tobytes() != initial[1].tobytes()
        env.restore(1, saved)
        np.testing.assert_array_equal(env.replay_post_frames, initial)
        env.copy_matches_from(env, [1], [0])
        np.testing.assert_array_equal(env.replay_post_frames[1], initial[0])
