"""Quarter degree coverage planning and OSMSHP record envelopes."""

import math
import numpy as np
import shapely as s
from shapely.geometry import box


def tiles(bounds, step=0.25):
    x, y, u, v = bounds
    for i in range(math.floor(x / step), math.ceil(u / step)):
        for j in range(math.floor(y / step), math.ceil(v / step)):
            yield (i * step, j * step, (i + 1) * step, (j + 1) * step)


def tile_id(b):
    return f"{round(b[0]*1e7)}_{round(b[1]*1e7)}"


def index(path):
    # SHX offsets are big-endian 16-bit word counts. Read only the record envelopes.
    offsets = (
        np.memmap(path.with_suffix(".shx"), dtype=">u4", mode="r", offset=100)
        .reshape(-1, 2)[:, 0]
        .astype("int64")
        * 2
        + 12
    )
    data = np.memmap(path, dtype="uint8", mode="r")
    return np.ascontiguousarray(data[offsets[:, None] + np.arange(32)]).view("<f8")
