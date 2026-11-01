"""Where this repository and the decomp are, for the port's tools.

PORT_ROOT is the root of this repository. DECOMP_ROOT is the decomp checkout: the `decomp/` submodule, or the directory named
by the PORT_DECOMP_DIR environment variable (the same override as the CMake cache variable of that name).
"""
import os
from pathlib import Path

PORT_ROOT = Path(__file__).resolve().parents[1]
DECOMP_ROOT = Path(os.environ.get("PORT_DECOMP_DIR") or (PORT_ROOT / "decomp")).resolve()
