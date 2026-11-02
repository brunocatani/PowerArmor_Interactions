"""Validate the authored power armor data and write it out as a C++ header.

CMake runs this at configure time:
    python -I build_power_armor.py data/power-armor-wheel.json build/include/PowerArmorData.h

The JSON is produced by the authoring tools in ROCK Interactive Objects. Every check below
guards an assumption the plugin code makes, so a bad file fails the build instead of the game.
"""
import json
import math
import sys
from pathlib import Path

SAMPLES_PER_BONE = 55       # opening motion samples per bone, spread evenly over the motion
FINGER_JOINTS = 15          # 5 fingers x 3 joints
COLLISION_CHILDREN = 17     # child shapes of the frame's collision compound
MAX_BONES = 100             # FrameScene keeps a fixed array of this size
MAX_CLOSE_CONTROLS = 4      # FrameScene keeps a fixed array of this size
REQUIRED_BONES = {"Wheel", "COM", "Back_Armor", "Tank_Armor"}
OPENING_SECONDS = 1.8       # sourceStop - sourceStart


def require(condition, message):
    if not condition:
        raise ValueError(message)


def vector(values, count):
    """C++ initializer for a vector of count finite numbers."""
    require(
        len(values) == count
        and all(isinstance(x, (int, float)) and math.isfinite(x) and abs(x) < 10000 for x in values),
        "Invalid vector",
    )
    return "{" + ",".join(f"{x:.12g}" for x in values) + "}"


def frame(transform):
    """C++ initializer for a geo::Frame {position, rotation (w, x, y, z), scale}."""
    q = transform["rotation"]  # stored as x, y, z, w
    require(abs(sum(x * x for x in q) - 1) < 0.0001, "Invalid quaternion")
    require(0.01 < transform["scale"] < 100, "Invalid scale")
    return "{" + vector(transform["position"], 3) + "," + vector([q[3], *q[:3]], 4) + "," + str(transform["scale"]) + "}"


def generate(source, destination):
    data = json.loads(Path(source).read_text())

    require(data["format"] == "rio-power-armor-wheel" and data["version"] == 1, "Unsupported profile")
    # The plugin's timing and rim geometry were qualified for exactly this clip segment and wheel.
    require(
        data["sourceStart"] == 1 and data["sourceStop"] == 2.8 and 1.55 < data["wheelTravel"] < 1.59,
        "Unqualified timeline",
    )
    require(data["rimRadius"] == 7 and data["rimDepth"] == 4, "Unqualified rim")
    # Source hashes are optional provenance, never an admission condition.
    require(
        1 <= len(data["bones"]) <= MAX_BONES and len(data["fingers"]) == FINGER_JOINTS,
        "Unbounded profile",
    )
    names = [bone["name"] for bone in data["bones"]]
    require(
        len(set(names)) == len(names) and REQUIRED_BONES <= set(names),
        "Missing or duplicated skeleton track",
    )

    lines = [
        "#pragma once",
        '#include "mechanism/PowerArmorControl.h"',
        "namespace rock_pa_interactions::power_armor::authored {",
    ]

    for index, bone in enumerate(data["bones"]):
        require(len(bone["samples"]) == SAMPLES_PER_BONE, "Incomplete source motion")
        samples = ",".join(frame(sample) for sample in bone["samples"])
        lines.append(f"inline constexpr std::array<Frame,{SAMPLES_PER_BONE}> samples{index}{{{{" + samples + "}};")

    lines.append(f'inline constexpr std::array<Bone,{len(data["bones"])}> bones{{{{')
    for index, bone in enumerate(data["bones"]):
        lines.append(
            "{" + json.dumps(bone["name"]) + "," + json.dumps(bone["parent"]) + "," + frame(bone["closed"])
            + f",samples{index}" + "},"
        )
    lines.append("}};")

    fingers = ",".join(frame(finger) for finger in data["fingers"])
    lines.append(f"inline constexpr std::array<Frame,{FINGER_JOINTS}> fingers{{{{" + fingers + "}};")

    require(len(data["collisionBindings"]) == COLLISION_CHILDREN, "Incomplete native PA collision binding")
    bindings = ",".join(
        "{" + json.dumps(binding["node"]) + "," + frame(binding["closedInRoot"]) + "}"
        for binding in data["collisionBindings"]
    )
    lines.append(f"inline constexpr std::array<CollisionBinding,{COLLISION_CHILDREN}> collisionBindings{{{{" + bindings + "}};")

    # Points on the open frame that close it when grabbed: an offset in an animated bone's space.
    controls = data["closeControls"]
    require(1 <= len(controls) <= MAX_CLOSE_CONTROLS, "Unbounded close controls")
    require(all(control["node"] in names for control in controls), "Close control on a bone the profile does not animate")
    closes = ",".join("{" + json.dumps(control["node"]) + "," + vector(control["offset"], 3) + "}" for control in controls)
    lines.append(f"inline constexpr std::array<CloseControl,{len(controls)}> closeControls{{{{" + closes + "}};")

    # Profile{model, clipHash, bones, fingers, travel, openingSeconds, rimRadius, rimDepth, collisionBindings, closeControls}
    lines.append(
        "inline constexpr Profile profile{"
        + json.dumps(data["model"]) + "," + json.dumps(data.get("clipHash", ""))
        + f',bones,fingers,{data["wheelTravel"]:.12g},{OPENING_SECONDS},{data["rimRadius"]:g},{data["rimDepth"]:g},collisionBindings,closeControls'
        + "};"
    )
    lines.append("}")

    path = Path(destination)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    generate(*sys.argv[1:])
