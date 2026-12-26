#!/usr/bin/env python3
"""Create disposable, deterministic media fixtures for PixelTerm benchmarks."""

import argparse
import pathlib
import shutil
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=pathlib.Path, help="new or empty output directory")
    parser.add_argument(
        "--image-benchmark",
        type=pathlib.Path,
        default=pathlib.Path("bin/benchmarks/image"),
        help="built image benchmark binary (default: bin/benchmarks/image)",
    )
    parser.add_argument("--ffmpeg", default="ffmpeg", help="FFmpeg executable")
    args = parser.parse_args()

    output = args.directory.expanduser().resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        parser.error(f"output directory is not empty: {output}")

    image_benchmark = args.image_benchmark.expanduser().resolve()
    if not image_benchmark.is_file():
        parser.error(f"image benchmark does not exist: {image_benchmark}")
    if not shutil.which(args.ffmpeg):
        parser.error(f"FFmpeg executable not found: {args.ffmpeg}")

    try:
        subprocess.run(
            [
                args.ffmpeg,
                "-hide_banner",
                "-loglevel",
                "error",
                "-y",
                "-f",
                "lavfi",
                "-i",
                "testsrc2=size=3840x2160:rate=24",
                "-frames:v",
                "24",
                "-an",
                "-c:v",
                "libx264",
                "-preset",
                "ultrafast",
                "-crf",
                "23",
                "-pix_fmt",
                "yuv420p",
                str(output / "clip-4k24.mp4"),
            ],
            check=True,
        )
        subprocess.run([str(image_benchmark), "setup"], cwd=output, check=True)
    except BaseException:
        for child in output.iterdir():
            if child.is_dir():
                shutil.rmtree(child)
            else:
                child.unlink()
        raise
    print(f"fixtures={output}")
    print(f"video={output / 'clip-4k24.mp4'}")
    print(f"images={output / 'image-fixtures'}")


if __name__ == "__main__":
    main()
