"""Build an independent single-match controller stream for Clang PGO."""

import random
import sys

from tools.performance.simulation import case, inputs, sim


def training_cases():
    """Exercise both common TAS pairs and a mix of the rest of the roster."""
    c = sim.Character
    pairs = [
        (c.FALCON, c.MARTH),
        (c.FALCON, c.FOX),
        (c.MARTH, c.FOX),
        (c.FOX, c.FALCO),
        (c.KIRBY, c.KIRBY),
        (c.FALCON, c.PIKACHU),
        (c.FALCON, c.MARTH),
    ]
    rng = random.Random(77321)
    roster = list(c)
    for stage in sim.Stage:
        others = [(rng.choice(roster), rng.choice(roster)) for _ in range(4)]
        for pair in pairs + others:
            seed = rng.getrandbits(32)
            yield case(stage, pair, seed, inputs(seed, 8800))


if __name__ == "__main__":
    for item in training_cases():
        item.write(sys.stdout.buffer, 1)
