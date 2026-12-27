#!/usr/bin/env python3
"""Run a benchmark repeatedly, optionally alternating against a baseline binary."""

import argparse
import math
import pathlib
import statistics
import subprocess
import sys
import tempfile


def parse_sample(stdout, command):
    line = stdout.strip().splitlines()
    if len(line) != 1 or not line[0].startswith("ms="):
        raise RuntimeError(f"benchmark must print one key=value line: {command!r}: {stdout!r}")
    fields = dict(part.split("=", 1) for part in line[0].split() if "=" in part)
    try:
        for metric in ('ms', 'rss'):
            if metric in fields:
                value = float(fields[metric])
                if not math.isfinite(value) or value <= 0:
                    raise ValueError(metric)
                fields[metric] = value
        return fields
    except (KeyError, ValueError) as error:
        raise RuntimeError(f"invalid measurement from {command!r}: {line[0]!r}") from error


def check_workload(base, sample):
    for key in ('frames', 'cells', 'geometry', 'count', 'files', 'mode', 'calls'):
        if base.get(key) != sample.get(key):
            raise RuntimeError(f"{key} changed: {base.get(key)} -> {sample.get(key)}")
    if ('rss' in base) != ('rss' in sample):
        raise RuntimeError('inconsistent RSS reporting')


def severity(base, base_mad, candidate, candidate_mad):
    if candidate > base * 1.2 and candidate - base > 3 * (base_mad + candidate_mad):
        return 'error'
    if candidate > base * 1.1:
        return 'warning'
    return None


def run_once(command, setup_image, timeout):
    with tempfile.TemporaryDirectory(prefix="pixelterm-bench-") as workdir:
        if setup_image:
            subprocess.run([command[0], "setup"], cwd=workdir, check=True, timeout=timeout,
                           stdout=subprocess.DEVNULL)
        try:
            result = subprocess.run(command, cwd=workdir, check=True, timeout=timeout, text=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except subprocess.CalledProcessError as error:
            if error.stderr:
                print(error.stderr, file=sys.stderr, end="" if error.stderr.endswith("\n") else "\n")
            raise
        return parse_sample(result.stdout, command)


def resolve_existing_args(command, caller_cwd):
    resolved = [command[0]]
    for argument in command[1:]:
        path = pathlib.Path(argument).expanduser()
        if not path.is_absolute() and (caller_cwd / path).exists():
            resolved.append(str((caller_cwd / path).resolve()))
        else:
            resolved.append(argument)
    return resolved


def summarize(values):
    median = statistics.median(values)
    mad = statistics.median(abs(value - median) for value in values)
    return median, mad


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=7, help="measured processes per version")
    parser.add_argument("--warmups", type=int, default=1, help="unreported processes per version")
    parser.add_argument("--baseline", type=pathlib.Path, help="baseline benchmark binary")
    parser.add_argument("--check", action="store_true", help="report and fail on clear regressions")
    parser.add_argument("--timeout", type=float, default=90, help="seconds per process")
    parser.add_argument("command", nargs=argparse.REMAINDER,
                        help="candidate binary and its arguments; put after --")
    args = parser.parse_args()
    if args.check and (not args.baseline or args.runs < 5):
        parser.error("--check requires --baseline and at least five runs")
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if args.runs < 1 or args.warmups < 0 or not command:
        parser.error("runs must be positive; command is required after --")
    if args.timeout <= 0:
        parser.error("timeout must be positive")

    caller_cwd = pathlib.Path.cwd()
    command = resolve_existing_args(command, caller_cwd)
    command[0] = str(pathlib.Path(command[0]).expanduser().resolve())
    if args.baseline:
        baseline = [str(args.baseline.expanduser().resolve()), *command[1:]]
        if not pathlib.Path(baseline[0]).is_file():
            parser.error(f"baseline binary does not exist: {baseline[0]}")
    else:
        baseline = None
    if not pathlib.Path(command[0]).is_file():
        parser.error(f"candidate binary does not exist: {command[0]}")
    setup_image = (pathlib.Path(command[0]).name == "image" and len(command) == 2 and
                   command[1] not in ("setup", "rgba"))
    if baseline and pathlib.Path(baseline[0]).name != pathlib.Path(command[0]).name:
        parser.error("baseline and candidate binaries must use the same benchmark name")

    variants = [("candidate", command)]
    if baseline:
        variants.insert(0, ("baseline", baseline))
    values = {name: [] for name, _ in variants}
    for name, executable in variants:
        for _ in range(args.warmups):
            run_once(executable, setup_image, args.timeout)

    # Reverse the first-run order each round to reduce systematic drift.
    for index in range(args.runs):
        order = variants if index % 2 == 0 else list(reversed(variants))
        for name, executable in order:
            sample = run_once(executable, setup_image, args.timeout)
            if args.check and values['baseline']:
                check_workload(values['baseline'][0], sample)
            values[name].append(sample)

    label = pathlib.Path(command[0]).name + " " + " ".join(command[1:])
    if baseline:
        failed = False
        metrics = ['ms']
        if args.check and 'rss' in values['baseline'][0]:
            metrics.append('rss')
        for metric in metrics:
            base, base_mad = summarize([v[metric] for v in values['baseline']])
            current, current_mad = summarize([v[metric] for v in values['candidate']])
            change = (current / base - 1.0) * 100.0
            print(f"case={label} runs={args.runs} baseline_{metric}={base:.3f} "
                  f"baseline_mad_{metric}={base_mad:.3f} candidate_{metric}={current:.3f} "
                  f"candidate_mad_{metric}={current_mad:.3f} change_pct={change:+.2f}")
            level = severity(base, base_mad, current, current_mad)
            if args.check and level:
                print(f"::{level}::{label} {metric} increased {change:.2f}%")
                failed |= level == 'error'
        if failed:
            return 1
    else:
        median, mad = summarize([v['ms'] for v in values['candidate']])
        print(f"case={label} runs={args.runs} median_ms={median:.3f} mad_ms={mad:.3f}")


if __name__ == "__main__":
    sys.exit(main())
