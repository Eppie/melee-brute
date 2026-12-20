"""Time one native Melee match on one CPU, including the opening countdown.

Build with make simulation-benchmark simulation-profile, make simulation-fast
simulation-fast-profile for --fast, or make simulation-sanitize for --sanitize.
Only msl_core_match_step
runs in the measured loop. The profiler and PC sampler use separate passes.
"""

from __future__ import annotations

import argparse
from collections import Counter
from dataclasses import dataclass
import itertools
import json
import os
from pathlib import Path
import statistics
import struct
import subprocess
from tempfile import TemporaryFile

import numpy as np

import melee_sim as sim
from melee_sim.env_batch import _write_match_config
from tools.data.raw import raw_dir
from tools.performance.report_subsystem_profile import (
    BUCKET_RE,
    OWNER_RE,
    load_symbols,
    symbol_name,
)

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/melee_core"
FIRST_FRAME = -123
LAST_FRAME = 8 * 60 * 60 + FIRST_FRAME
MAX_FRAMES = LAST_FRAME - FIRST_FRAME + 1
PAD = sim.dtypes.input_player_dtype()


@dataclass
class Case:
    config: sim.MatchConfig
    inputs: np.ndarray
    kind: str

    def write(self, stream, runs):
        if (
            self.inputs.dtype != PAD
            or self.inputs.shape != (len(self.inputs), 4)
            or not 1 <= len(self.inputs) <= MAX_FRAMES
        ):
            raise ValueError("Expected a raw four-port input tape")
        row = np.zeros(1, dtype=sim.dtypes.match_config_dtype())
        _write_match_config(row[0], self.config, 0, 2)
        stream.write(row.tobytes())
        stream.write(struct.pack("<II", len(self.inputs), runs))
        stream.write(self.inputs.tobytes())


def inputs(seed, frames, neutral=False):
    """Precompute in-gate control states with no pause or disconnected pads."""
    if not 1 <= frames <= MAX_FRAMES:
        raise ValueError("Frame count outside the eight-minute game")
    # Generate the same game for a given seed, even for a short prefix sweep.
    tape = np.zeros((MAX_FRAMES, 4), dtype=PAD)
    if not neutral:
        rng = np.random.default_rng(seed)
        p = tape[1:, :2]  # reset provides the initial neutral input at -123
        axes = np.array(
            [(0, 0)] * 4
            + [
                (80, 0),
                (-80, 0),
                (0, 80),
                (0, -80),
                (56, 56),
                (-56, 56),
                (56, -56),
                (-56, -56),
            ],
            dtype=np.int8,
        )
        move = axes[rng.integers(len(axes), size=p.shape)]
        p["main_x"], p["main_y"] = move[..., 0], move[..., 1]
        c = axes[rng.integers(len(axes), size=p.shape)]
        c[rng.random(p.shape) < 0.8] = 0
        p["c_x"], p["c_y"] = c[..., 0], c[..., 1]
        buttons = [0] * 8 + [
            sim.BUTTON_A,
            sim.BUTTON_B,
            sim.BUTTON_X,
            sim.BUTTON_Y,
            sim.BUTTON_Z,
            sim.BUTTON_L,
            sim.BUTTON_R,
        ]
        p["buttons"] = rng.choice(buttons, size=p.shape)
        p["l"] = (p["buttons"] == sim.BUTTON_L) * 140
        p["r"] = (p["buttons"] == sim.BUTTON_R) * 140
    return tape[:frames]


def case(stage, pair, seed, tape, kind="random", colors=None, frozen=False):
    colors = colors or (0, int(pair[0] == pair[1]))
    players = tuple(sim.PlayerConfig(c, costume=k) for c, k in zip(pair, colors, strict=True))
    return Case(
        sim.MatchConfig(
            players=players,
            stage=stage,
            seed=seed,
            stocks=4,
            max_frame=LAST_FRAME,
            ucf_cardinals_1_0_enabled=False,
            stadium_transformations=stage == sim.Stage.POKEMON_STADIUM and not frozen,
        ),
        tape,
        kind,
    )


def recording(folder):
    spec = json.loads((folder / "config.json").read_text())["match"]
    if spec.get("stocks", 4) != 4 or len(spec["chars"]) != 2:
        raise ValueError("Expected four-stock singles")
    rows = np.load(folder / "inputs.npy", allow_pickle=False)
    tape = np.concatenate([np.zeros((1, 4), dtype=PAD), rows])
    return case(
        sim.Stage[spec["stage"]],
        spec["chars"],
        spec["seed"],
        tape,
        "recorded",
        spec["colors"],
        not spec.get("stadium_transformations", False),
    )


def execute(cases, runs, cpu, mode="speed", *, fast=False):
    directory = {"profile": "subsystem-profile", "sanitize": "sanitize"}.get(mode, "native-release")
    binary = (BUILD / "fast" if fast else BUILD) / directory / "simulation-bench"
    cmd = ["taskset", "-c", str(cpu), str(binary), str(raw_dir())]
    if mode == "sample":
        cmd.append("--sample")
    with TemporaryFile() as jobs:
        for item in cases:
            item.write(jobs, runs)
        jobs.seek(0)
        result = subprocess.run(cmd, stdin=jobs, stdout=subprocess.PIPE, text=True, check=True)
    return binary, result.stdout.splitlines()


def timings(cases, runs, lines):
    rows = [line.split() for line in lines if line.startswith("run ")]
    if len(rows) != len(cases) * runs:
        raise ValueError("Incomplete benchmark output")
    results = []
    for i, item in enumerate(cases):
        config = item.config
        group = rows[i * runs : (i + 1) * runs]
        frames = int(group[0][2])
        if any(
            len(row) != 9 or int(row[1]) != n or int(row[2]) != frames or row[5:] != group[0][5:]
            for n, row in enumerate(group, 1)
        ):
            raise ValueError("Inconsistent simulation across repetitions")
        wall = [int(row[3]) for row in group]
        cpu = [int(row[4]) for row in group]
        results.append(
            dict(
                workload=item.kind,
                stage=config.stage.name,
                stadium_transformations=config.stadium_transformations,
                players=[sim.Character(p.character).name for p in config.players],
                seed=config.seed,
                frames=frames,
                last_frame=FIRST_FRAME + frames - 1,
                stocks=list(map(int, group[0][6:8])),
                end_rng=group[0][5],
                digest=group[0][8],
                median_fps=round(frames * 1e9 / statistics.median(wall)),
                best_fps=round(frames * 1e9 / min(wall)),
                thread_fps=round(frames * 1e9 / statistics.median(cpu)),
                wall_ns=wall,
                thread_ns=cpu,
            )
        )
    return results


def shares(table, total):
    return {name: round(100 * value / total, 3) for name, value in table.most_common()}


def counters(binary, lines):
    addresses, symbols = load_symbols(binary)
    buckets, owners, pose = Counter(), Counter(), Counter()
    for line in lines:
        if line.startswith("pose_count "):
            _, key, value = line.split()
            pose[key] += int(value)
        if m := BUCKET_RE.match(line):
            buckets[m[1]] += int(m[3])
        if m := OWNER_RE.match(line):
            owners[symbol_name(int(m[1], 16), addresses, symbols)] += int(m[3])
    total = buckets["step"]
    if not total or buckets["observation"] or buckets["terminal"]:
        raise ValueError("Expected pure simulation counters")
    frames = sum(int(l.split()[2]) for l in lines if l.startswith("run "))
    return dict(
        inclusive_pct=shares(buckets, total),
        scheduler_callbacks_pct=shares(owners, total),
        counts_per_frame={k: round(v / frames, 3) for k, v in pose.items()},
    )


def samples(binary, lines):
    addresses, symbols = load_symbols(binary)
    pc = Counter(int(l.split()[1], 16) for l in lines if l.startswith("pc "))
    functions = Counter()
    for address, count in pc.items():
        name = symbol_name(address, addresses, symbols).split("+0x")[0]
        if address > addresses[-1] or address < addresses[0]:
            name = "outside executable"
        functions[name] += count
    if not functions:
        raise ValueError("No PC samples collected. Increase the run count.")
    return dict(count=functions.total(), self_pct=shares(functions, functions.total()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu", type=int, default=min(os.sched_getaffinity(0)))
    parser.add_argument("--runs", type=int, default=7, help="timed repetitions per case")
    parser.add_argument("--seed", type=int, help="game and controller seed (default 12)")
    parser.add_argument(
        "--frames", type=int, help="cap including the countdown (default full game)"
    )
    parser.add_argument("--stage", nargs="+", choices=sim.Stage.__members__)
    parser.add_argument("--players", nargs=2, choices=sim.Character.__members__)
    parser.add_argument("--fast", action="store_true", help="use the Clang PGO build")
    parser.add_argument("--sanitize", action="store_true", help="run with ASan and UBSan")
    parser.add_argument("--frozen-stadium", action="store_true")
    parser.add_argument("--neutral", action="store_true", help="hold both controllers neutral")
    parser.add_argument(
        "--sweep", choices=["mirrors", "all"], help="all mirrors or all ordered pairs"
    )
    parser.add_argument(
        "--recording", type=Path, help="showmatch directory with config.json and inputs.npy"
    )
    parser.add_argument(
        "--profile", action="store_true", help="extra pass with inclusive cycle counts"
    )
    parser.add_argument(
        "--sample-runs", type=int, default=0, help="extra repetitions for PC sampling"
    )
    parser.add_argument("--json", type=Path, help="save the raw timings and profile")
    args = parser.parse_args()
    if args.sanitize and (args.fast or args.profile or args.sample_runs):
        parser.error("--sanitize requires the standalone diagnostic build")
    if not 1 <= args.runs < 2**32 - 1 or not 0 <= args.sample_runs < 2**32 - 1:
        parser.error("Use positive runs and a nonnegative sample count")
    if args.cpu not in os.sched_getaffinity(0):
        parser.error("Choose an available logical CPU")
    if args.recording:
        if (
            args.sweep
            or args.players
            or args.stage
            or args.neutral
            or args.frozen_stadium
            or args.seed is not None
            or args.frames is not None
        ):
            parser.error("A recording supplies its own match settings and inputs")
        cases = [recording(args.recording)]
    else:
        if args.seed is None:
            args.seed = 12
        if args.frames is None:
            args.frames = MAX_FRAMES
        if not 1 <= args.frames <= MAX_FRAMES or not 0 <= args.seed < 2**32:
            parser.error(
                "Use a frame count within the eight-minute game and a 32-bit unsigned seed"
            )
        if args.sweep and args.players:
            parser.error("Choose a roster sweep or a player pair")
        stages = [sim.Stage[s] for s in (args.stage or ["POKEMON_STADIUM"])]
        if args.frozen_stadium and sim.Stage.POKEMON_STADIUM not in stages:
            parser.error("--frozen-stadium requires Pokémon Stadium")
        if args.sweep == "mirrors":
            pairs = [(c, c) for c in sim.Character]
        elif args.sweep:
            pairs = list(itertools.product(sim.Character, repeat=2))
        else:
            pairs = [tuple(sim.Character[c] for c in (args.players or ["FALCON", "MARTH"]))]
        tape = inputs(args.seed, args.frames, args.neutral)
        cases = [
            case(
                stage,
                pair,
                args.seed,
                tape,
                "neutral" if args.neutral else "random",
                frozen=args.frozen_stadium,
            )
            for stage in stages
            for pair in pairs
        ]
    if (args.profile or args.sample_runs) and len(cases) != 1:
        parser.error("Profile one case at a time")
    mode = "sanitize" if args.sanitize else "speed"
    binary, lines = execute(cases, args.runs, args.cpu, mode, fast=args.fast)
    rows = timings(cases, args.runs, lines)
    report = dict(cpu=args.cpu, binary=str(binary), cases=rows)
    for row in sorted(rows, key=lambda r: -r["median_fps"])[:12]:
        print(
            row["stage"],
            *row["players"],
            row["workload"],
            row["frames"],
            "frames",
            f"{row['median_fps']:,} fps median, {row['best_fps']:,} best",
        )
    for mode, runs in [("profile", args.runs if args.profile else 0), ("sample", args.sample_runs)]:
        if not runs:
            continue
        binary, lines = execute(cases, runs, args.cpu, mode, fast=args.fast)
        check = timings(cases, runs, lines)[0]
        if any(rows[0][key] != check[key] for key in ("frames", "end_rng", "stocks", "digest")):
            raise ValueError("Profile diverged from speed measurement")
        report[mode] = (counters if mode == "profile" else samples)(binary, lines)
        for name, group in report[mode].items():
            print(name, dict(list(group.items())[:12]) if isinstance(group, dict) else group)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
