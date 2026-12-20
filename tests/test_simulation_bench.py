from __future__ import annotations

import os
import sys

import numpy as np
import pytest

from tools.performance import simulation as bench


def test_tape_prefix_and_pad_range():
    tape = bench.inputs(123, bench.MAX_FRAMES)
    np.testing.assert_array_equal(tape[:2000], bench.inputs(123, 2000))
    assert not tape[0].tobytes().strip(b"\0")
    assert not tape[:, 2:].tobytes().strip(b"\0")
    for name in ("main", "c"):
        x = tape[name + "_x"].astype(int)
        y = tape[name + "_y"].astype(int)
        assert (x**2 + y**2).max() <= 80**2
    assert not bench.inputs(1, 2000, neutral=True).tobytes().strip(b"\0")


def test_timing_rejects_different_results():
    job = bench.case(bench.sim.Stage.BATTLEFIELD, (2, 18), 12, bench.inputs(12, 2))
    lines = ["run 1 2 20 19 ab 4 4 0a", "run 2 2 20 19 ab 4 4 0b"]
    with pytest.raises(ValueError, match="Inconsistent"):
        bench.timings([job], 2, lines)


@pytest.mark.skipif(sys.platform != "linux", reason="native Linux sanitizers")
def test_sanitized_versus_tapes(monkeypatch):
    if not (bench.BUILD / "sanitize/simulation-bench").is_file():
        pytest.skip("build simulation-sanitize to check the native simulator")
    # UBSan recovers by default, which would let the child process exit successfully.
    monkeypatch.setenv("UBSAN_OPTIONS", "halt_on_error=1")
    c = bench.sim.Character
    tape = bench.inputs(12, 1800)
    jobs = [bench.case(stage, (c.FALCON, c.MARTH), 12, tape) for stage in bench.sim.Stage]
    jobs.append(
        bench.case(
            bench.sim.Stage.MUSHROOM_KINGDOM_II,
            (c.MARIO, c.FALCON),
            193847,
            bench.inputs(193847, 1800),
        )
    )
    _, lines = bench.execute(jobs, 1, min(os.sched_getaffinity(0)), "sanitize")
    results = bench.timings(jobs, 1, lines)
    assert all(row["frames"] == len(tape) or 0 in row["stocks"] for row in results)


@pytest.mark.skipif(sys.platform != "linux", reason="native Linux benchmark")
def test_scalar_timing_matches_public_match():
    if not all(
        (bench.BUILD / variant / "simulation-bench").is_file()
        for variant in ("native-release", "subsystem-profile")
    ):
        pytest.skip("build simulation-benchmark and simulation-profile to compare")
    job = bench.case(bench.sim.Stage.POKEMON_STADIUM, (2, 18), 12, bench.inputs(12, bench.MAX_FRAMES))
    cpu = min(os.sched_getaffinity(0))
    reports = []
    for mode in ("speed", "profile"):
        binary, lines = bench.execute([job], 2, cpu, mode)
        reports.append(bench.timings([job], 2, lines)[0])
    profile = bench.counters(binary, lines)
    assert profile["counts_per_frame"]["joints"] > 0
    assert profile["inclusive_pct"]["observation"] == 0
    assert profile["inclusive_pct"]["terminal"] == 0

    with bench.sim.EnvBatch(1, length=128, action_format="raw") as env:
        env.configure_matches([job.config])
        env.reset_all()
        assert env.current_frame[0]["frame_id"] == bench.FIRST_FRAME
        for index, row in enumerate(job.inputs[1:], 1):
            if env.t == env.length:
                env.reset_cursor()
            env.current_action_frame[0]["players"] = row
            env.step()
            if env.terminal_at(env.t - 1)[0]["stockout"]:
                break
        else:
            pytest.fail("Expected a stockout before timeout")
        end = env.current_frame[0]
        digest = 14695981039346656037
        for byte in end.tobytes():
            digest = ((digest ^ byte) * 1099511628211) % 2**64
        for report in reports:
            assert report["frames"] == index + 1
            assert report["last_frame"] == end["frame_id"]
            assert report["digest"] == f"{digest:016x}"
