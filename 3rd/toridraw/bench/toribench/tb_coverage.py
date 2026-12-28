#!/usr/bin/env python3
"""Every kernel file is timed by something, or this fails.

Three things time a kernel: direct replay (tb_leaves.def names the file), a
whole pipeline (tb_draw.c names the kernel object), or a stage or frame that
runs through it (THROUGH, below). A file under impl/, kernels/, families/ or
bench/ that none of them claims is a kernel somebody added and nobody times.

ELSEWHERE is the honest list of what this program does not time, and why. It is
printed on every run so that it cannot be forgotten.
"""

import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
LIB = HERE.parent.parent

# Files with no call of their own to replay, and the job that runs them.
THROUGH = [
    (r"impl/projection/projection\.perspective\.prepared\.", "project.perspective"),
    (r"impl/projection/projection\.perspective\.portable\.", "project.perspective"),
    (r"impl/projection/zdiv/", "project.perspective"),
    (r"impl/projection/projection\.bound\.", "project.perspective"),
    (r"impl/projection/projection\.scalar_reference\.", "project.perspective"),
    (r"impl/projection/projection\.parallel\.", "project.parallel"),
    (r"impl/projection/projection\.perspective\.zbuf_osrs\.", "frame.client-depth"),
    (r"impl/facesort/", "sort.faces"),
    (r"impl/raster/walk/walk\.batched\.", "frame.painter"),
    (r"impl/raster/walk/walk\.zbuf_osrs\.", "frame.client-depth"),
    (r"impl/raster/dispatch/tri\.zbuf_osrs\.", "frame.client-depth"),
    (r"impl/raster/dispatch/tri\.zbuf\.", "frame.depth"),
    (r"impl/raster/dispatch/", "frame.painter"),
    (r"impl/raster/segment/segment\.dispatch\.", "frame.segment"),
    # The row filler inside the flat-textured triangles.
    (r"impl/raster/span/span\.texshadeflat\.perspective\.", "texflat.plane.*"),
    # Spans are inlined into the triangles that own them.
    (r"impl/raster/span/span\.solid\.segment\.", "flat.opaque"),
    (r"impl/raster/span/span\.tex\.affine\.zbuf\.", "tex.affine.opaque.depth"),
    (r"impl/raster/span/span\.tex\.gates\.", "tex.plane.alpha"),
    (r"impl/raster/span/span\.tex\.", "tex.plane.opaque"),
    (r"impl/raster/span/span\.gouraudhsllightness\.alpha\.", "blend.linear4.alpha"),
    # Whole frames have a program of their own.
    (r"(impl/frame|kernels)/frame\.", "bench/globalraster"),
    (r"kernels/table\.software_(reverse|bands|sheets)\.", "bench/globalraster"),
    (r"families/projection\.parallel", "project.parallel"),
    (r"families/projection\.perspective", "project.perspective"),
    (r"impl/raster/asm/tri\.(flat|gouraudhsllightness|tex)\.presorted\.aarch(64|32)\.S$", "the run_ kernels"),
]

ELSEWHERE = [
    (r"\.xtensa\.S$", "runs only on an ESP32-S3; see test/xtensa"),
    (r"\.i686\.S$", "32-bit Windows lane, not built by this Makefile yet"),
    (r"span\.tex\.x64\.S$", "64-bit Windows lane, not built by this Makefile yet"),
    (r"bench/projection\.perspective\.fast\.sse2\.h$", "timed by toridraw_proj_bench.c"),
]


def main() -> int:
    leaves = (HERE / "tb_leaves.def").read_text()
    replayed = set(re.findall(r'"(impl/[^"]+)"', leaves))
    draw = (HERE / "tb_draw.c").read_text()
    table = draw[draw.index("g_tb_pipelines[]"):draw.index("g_tb_pipeline_count")]
    objects = set(re.findall(r"\b((?:sd|hd|projection|facesort|table)\.\w+)", table))

    files = []
    for folder, pattern in (("impl", "**/*.[cS]"), ("kernels", "*.c"), ("families", "*.c"), ("bench", "*.h")):
        files += [p.relative_to(LIB).as_posix() for p in (LIB / folder).glob(pattern)]

    missing, elsewhere, counts = [], [], {"replay": 0, "pipeline": 0, "through": 0}
    for f in sorted(files):
        reason = next((why for rule, why in ELSEWHERE if re.search(rule, f)), None)
        if f in replayed:
            counts["replay"] += 1
        elif f.startswith("kernels/"):
            name = f[len("kernels/"):].removesuffix(".u.c")
            if name in objects:
                counts["pipeline"] += 1
            elif any(re.search(rule, f) for rule, _ in THROUGH):
                counts["through"] += 1
            else:
                missing.append(f)
        elif reason:
            elsewhere.append((f, reason))
        elif any(re.search(rule, f) for rule, _ in THROUGH):
            counts["through"] += 1
        else:
            missing.append(f)

    stale = sorted(f for f in replayed if not (LIB / f).exists())
    print(
        f"{len(files)} kernel files: {counts['replay']} replayed directly, "
        f"{counts['pipeline']} named by a pipeline, {counts['through']} timed through a stage or frame"
    )
    for f, why in elsewhere:
        print(f"  not timed here: {f}  ({why})")
    for f in stale:
        print(f"FAIL tb_leaves.def names {f}, which does not exist")
    for f in missing:
        print(f"FAIL nothing times {f}")
    print(f"missing: {len(missing)}")
    return 1 if missing or stale else 0


if __name__ == "__main__":
    sys.exit(main())
