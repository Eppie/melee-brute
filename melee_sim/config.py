from __future__ import annotations

from dataclasses import dataclass
from enum import IntEnum


class Character(IntEnum):
    FOX = 1
    MEWTWO = 16
    GAMEWATCH = 24
    FALCON = 2
    DONKEY_KONG = 3
    GANONDORF = 25
    YOSHI = 14
    BOWSER = 5
    SHEIK = 7
    PEACH = 9
    ICE_CLIMBERS = 10
    PIKACHU = 12
    PICHU = 23
    KIRBY = 4
    SAMUS = 13
    NESS = 8
    LINK = 6
    YOUNG_LINK = 20
    JIGGLYPUFF = 15
    LUIGI = 17
    MARIO = 0
    DRMARIO = 21
    MARTH = 18
    ROY = 26
    ZELDA = 19
    FALCO = 22


class Stage(IntEnum):
    """Standard Versus stages by external list ID (Slippi game start)."""

    FOUNTAIN_OF_DREAMS = 2
    POKEMON_STADIUM = 3
    PEACHS_CASTLE = 4
    KONGO_JUNGLE = 5
    BRINSTAR = 6
    CORNERIA = 7
    YOSHIS_STORY = 8
    ONETT = 9
    MUTE_CITY = 10
    RAINBOW_CRUISE = 11
    JUNGLE_JAPES = 12
    GREAT_BAY = 13
    HYRULE_TEMPLE = 14
    BRINSTAR_DEPTHS = 15
    YOSHIS_ISLAND = 16
    GREEN_GREENS = 17
    FOURSIDE = 18
    MUSHROOM_KINGDOM = 19
    MUSHROOM_KINGDOM_II = 20
    VENOM = 22
    POKE_FLOATS = 23
    BIG_BLUE = 24
    ICICLE_MOUNTAIN = 25
    FLAT_ZONE = 27
    DREAM_LAND_N64 = 28
    YOSHIS_ISLAND_N64 = 29
    KONGO_JUNGLE_N64 = 30
    BATTLEFIELD = 31
    FINAL_DESTINATION = 32


class WhispyBlowDirection(IntEnum):
    NONE = 0
    LEFT = 1
    RIGHT = 2


@dataclass(frozen=True, slots=True)
class PlayerConfig:
    character: int | Character
    team_id: int | None = None
    facing: int | None = None
    controller_port: int | None = None
    costume: int = 0
    handicap: int = 9
    start_percent: int = 0


@dataclass(frozen=True, slots=True)
class MatchConfig:
    stage: int | Stage = Stage.FINAL_DESTINATION
    players: tuple[PlayerConfig, ...] | None = None
    seed: int | None = None
    max_frame: int = -1
    stocks: int = 4
    damage_ratio: float = 1.0
    is_teams: bool = False
    friendly_fire: bool = False
    viewpoint_player: int = 0
    ucf_cardinals_1_0_enabled: bool = True
    stadium_transformations: bool = False
    playback_spawn: bool = False
