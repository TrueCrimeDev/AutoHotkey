"""Expected fork version from the same components used by the resource compiler."""
from pathlib import Path
import re


def expected_version():
    header = Path(__file__).resolve().parents[1] / "source" / "ahkversion.h"
    values = dict(re.findall(r"^#define AHK_VER_(MAJOR|MINOR|ALPHA) (\d+)$",
                             header.read_text(encoding="utf-8"), re.M))
    return "{MAJOR}.{MINOR}-alpha.{ALPHA}+Console".format(**values)
