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


def _fox_marth_frame(stage, frames, seed=671513):
    """Replay two independently generated input streams from the countdown."""
    config = msl.MatchConfig(
        stage=stage, seed=seed, playback_spawn=True, ucf_cardinals_1_0_enabled=False,
        players=(msl.PlayerConfig(msl.Character.FOX), msl.PlayerConfig(msl.Character.MARTH)),
    )
    with msl.EnvBatch(1, length=2, action_format="raw", data_dir=DATA,
                      ucf_cardinals_1_0_enabled=False) as game:
        game.configure_matches([config])
        game.reset_all()
        rng = np.random.default_rng(198)
        pads = np.zeros((2400, 2), dtype=game.current_action_frame["players"].dtype)
        for port in pads.T:
            for tick in range(123, len(port), 9):
                port["main_x"][tick:tick+9] = rng.choice([-55, 0, 55, -80, 80])
                port["main_y"][tick:tick+9] = rng.choice([-65, 0, 0, 0, 65, 80])
                port["buttons"][tick] = rng.choice([0, 0, 0, 256, 1024, 512, 32])
                port["c_y"][tick+2:tick+4] = rng.choice([-80, 0, 0, 0, 80])
        for row in pads[:frames + 123]:
            game.current_action_frame["players"][0, :2] = row
            resets, _ = game.step_and_reset()
            assert not resets.any()
        assert game.current_frame[0]["frame_id"] == frames
        return game.current_frame[0].copy()


def _fox_marth_trace(stage, frames, seed=671513):
    return _fox_marth_frame(stage, frames, seed)["slots"][:2]


def test_corneria_laser_and_both_wings_stay_active_until_the_blast_zone():
    # The first shot appears on frame 816 and leaves the stage after 862.
    items = _fox_marth_frame(msl.Stage.CORNERIA, 862)["items"]
    shot = items[(items["exists"] != 0) & (items["spawn_id"] == 15)]
    assert len(shot) == 1 and shot[0]["type"] == 234
    assert shot[0]["pos_x"] == np.float32(-250.6826629638672)
    assert shot[0]["pos_y"] == np.float32(335.825439453125)
    wings = items[(items["exists"] != 0) & np.isin(items["spawn_id"], [16, 17])]
    assert sorted(wings["state"]) == [4, 5]
    assert (wings["pos_x"] == shot[0]["pos_x"]).all()


def test_mute_city_track_hit_uses_the_contact_damage():
    # Fox hits the road on frame 82. NTSC 1.02 reports eight percent and
    # seven frames of hitlag.
    fox, _ = _fox_marth_trace(msl.Stage.MUTE_CITY, 82)
    assert (fox["action_id"], fox["percent"], fox["hitlag"]) == (90, 8, 7)


def test_brinstar_breakable_support_transfers_the_hit_to_the_platform():
    # A hit on the left support moves the platform. Marth has already
    # taken 7% from the acid on frame 1039 in this Dolphin recording.
    _, marth = _fox_marth_trace(msl.Stage.BRINSTAR, 1489)
    assert marth["percent"] == 7
    assert marth["pos_x"] == np.float32(-61.82790756225586)


def test_mushroom_kingdom_ii_carpet_catches_fox():
    # Pidgit carries Fox onto the moving platform on frame 990.
    fox, _ = _fox_marth_trace(msl.Stage.MUSHROOM_KINGDOM_II, 990)
    assert (fox["action_id"], fox["jumps_left"]) == (18, 2)
    assert fox["pos_x"] == np.float32(57.6473388671875)
    assert fox["pos_y"] == np.float32(50.55279541015625)


def test_fourside_ufo_arrives_after_rooftop_contacts():
    # Fox lands on the UFO while using his up special.
    fox, _ = _fox_marth_trace(msl.Stage.FOURSIDE, 1939)
    assert (fox["action_id"], fox["jumps_left"]) == (43, 2)
    assert fox["pos_y"] == np.float32(72.77310180664062)


def test_green_greens_wind_stops_at_the_duration_limit():
    fox, marth = _fox_marth_trace(msl.Stage.GREEN_GREENS, 1553)
    assert fox["pos_x"] == np.float32(34.76203918457031)
    assert marth["pos_x"] == np.float32(33.684120178222656)


def test_mushroom_kingdom_brick_respawns_before_marths_attack():
    _, marth = _fox_marth_trace(msl.Stage.MUSHROOM_KINGDOM, 555)
    assert (marth["action_id"], marth["hitlag"]) == (68, 6)


def test_great_bay_tingle_platform_follows_the_balloon():
    # Without the synthetic ground actor, Marth lands on a stationary
    # collision line at the origin while he should still be airborne.
    _, marth = _fox_marth_trace(msl.Stage.GREAT_BAY, 810)
    assert (marth["action_id"], marth["jumps_left"]) == (67, 1)
    assert marth["pos_y"] == np.float32(11.806135177612305)


def test_great_bay_floating_platform_rounds_once():
    fox, _ = _fox_marth_trace(msl.Stage.GREAT_BAY, 99)
    assert fox["pos_y"] == np.float32(2.6367592811584473)


def test_kongo_jungle_platform_sway():
    _, marth = _fox_marth_trace(msl.Stage.KONGO_JUNGLE, 0)
    assert marth["pos_y"] == np.float32(24.57015037536621)


def test_rainbow_cruise_scrolling_during_countdown():
    fox, marth = _fox_marth_trace(msl.Stage.RAINBOW_CRUISE, -66)
    assert fox["pos_y"] == np.float32(46.76476287841797)
    assert marth["pos_y"] == np.float32(59.971412658691406)


def test_mute_city_moving_track_height():
    fox, _ = _fox_marth_trace(msl.Stage.MUTE_CITY, 509)
    assert fox["pos_y"] == np.float32(0.3561885952949524)


def test_brinstar_landing_on_the_bubble_floor():
    fox, _ = _fox_marth_trace(msl.Stage.BRINSTAR, 467)
    assert fox["pos_y"] == np.float32(2.682157516479492)


def test_green_greens_full_column_excludes_its_side_from_block_drops():
    # The next falling block intercepts Marth's up special one frame later
    # than it would if a full stack only disqualified its own column.
    _, marth = _fox_marth_trace(msl.Stage.GREEN_GREENS, 2131, seed=478932)
    assert marth["pos_y"] == np.float32(34.6992073059082)
    assert marth["hitlag"] == 5


def test_jungle_japes_shared_particle_rng_affects_klaptrap():
    # Common generators in the stage animation consume random draws
    # before the next Klaptrap spawn. Fox is caught on frame 1944.
    fox, _ = _fox_marth_trace(msl.Stage.JUNGLE_JAPES, 1944)
    assert (fox["percent"], fox["hitlag"], fox["action_id"]) == (48, 13, 89)


def test_peachs_castle_switch_appears_after_the_last_blink():
    # NTSC 1.02 with all four flag joints consuming their wind draws.
    before = _fox_marth_frame(msl.Stage.PEACHS_CASTLE, 269)["items"]
    assert not ((before["exists"] != 0) & (before["type"] == 160)).any()
    after = _fox_marth_frame(msl.Stage.PEACHS_CASTLE, 270)["items"]
    switch = after[(after["exists"] != 0) & (after["type"] == 160)]
    assert len(switch) == 1 and switch[0]["pos_x"] == -72
    # Retail xDD6 holds the joint/position tag, separate from the part ID.
    assert switch[0]["misc0"] == 1


def test_mute_city_car_follows_the_track_and_its_normal():
    for tick, x, y in [(1298, -40.554290771484375, 4.096368789672852),
                       (1303, -40.677947998046875, 3.9642014503479004)]:
        items = _fox_marth_frame(msl.Stage.MUTE_CITY, tick)["items"]
        car = items[(items["exists"] != 0) & (items["spawn_id"] == 4)]
        assert len(car) == 1 and car[0]["type"] == 160
        assert (car[0]["pos_x"], car[0]["pos_y"]) == (np.float32(x), np.float32(y))


def test_flat_zone_tools_keep_their_individual_fall_speeds():
    # With neutral pads NTSC 1.02 drops the five tool variants in this order.
    # Their first observed heights include the first step of their motion.
    expected = {2313: (2, 78.68), 2373: (4, 78.48), 2433: (1, 78.78),
                2553: (3, 78.58), 3033: (0, 78.88)}
    config = msl.MatchConfig(
        stage=msl.Stage.FLAT_ZONE, seed=671513, playback_spawn=True,
        ucf_cardinals_1_0_enabled=False,
        players=(msl.PlayerConfig(msl.Character.FOX), msl.PlayerConfig(msl.Character.MARTH)),
    )
    with msl.EnvBatch(1, length=2, action_format="raw", data_dir=DATA,
                      ucf_cardinals_1_0_enabled=False) as game:
        game.configure_matches([config])
        game.reset_all()
        for frame in range(-122, max(expected) + 1):
            game.current_action_frame["players"][:] = 0
            resets, _ = game.step_and_reset()
            assert not resets.any()
            if frame in expected:
                state, height = expected[frame]
                items = game.current_frame[0]["items"]
                tools = items[(items["exists"] != 0) & (items["type"] == 230)]
                tool = tools[tools["state"] == state]
                assert len(tool) == 1 and tool[0]["pos_y"] == np.float32(height)
                assert tool[0]["misc0"] == state
                assert all(tool[0][name] == 0 for name in ("misc1", "misc2", "misc3"))
