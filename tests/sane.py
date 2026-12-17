"""Exercise the actual SANE plugin loader. Only the fixture is allowed to scan."""
import os
import pathlib
import subprocess

root = pathlib.Path(__file__).resolve().parents[1] / "build" / "sane"
env = dict(os.environ, SANE_CONFIG_DIR=str(root / "fixture"))


def select(folder):
    env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, [
        str(root / folder), os.environ.get("LD_LIBRARY_PATH")]))


def scan(*args):
    return subprocess.check_output(["scanimage", "-d", "fsu101:fixture",
                                    "--format=pnm", *args], env=env)


def check(kind, width, height, *args):
    data = scan(*args)
    header, _, body = data.partition(b"\n")
    while body.startswith(b"#"):
        body = body.partition(b"\n")[2]
    shape, _, body = body.partition(b"\n")
    assert header == kind and list(map(int, shape.split())) == [width, height], (header, shape)
    if kind != b"P4":
        maximum, _, body = body.partition(b"\n")
        assert maximum == b"255"
    row = (width + 7) // 8 if kind == b"P4" else width * (3 if kind == b"P6" else 1)
    assert len(body) == row * height, (row, height, len(body))
    print(kind, width, height, len(body))
    return body[:row]


select("package")
probe = subprocess.run(["scanimage", "-L"], env=dict(env, SANE_DEBUG_DLL="5"),
                       capture_output=True)
assert b"fsu101" in probe.stderr and b"version 1.0.1" in probe.stderr, probe.stderr
assert b"fsu101:fixture" not in probe.stdout
select("fixture")
assert b"fsu101:fixture" in subprocess.check_output(["scanimage", "-L"], env=env)
assert b"--wait-for-button" in scan("-A")
row = check(b"P5", 2555, 4200)
assert row[0] > row[-1]
check(b"P6", 1277, 2100, "--preview", "--mode", "Color")
crop = ["-l", "25.4", "-t", "25.4", "-x", "25.4", "-y", "50.8"]
for dpi in (150, 200, 300, 400, 600, 1200):
    check(b"P5", dpi, dpi * 2, "--resolution", str(dpi), *crop)
assert check(b"P4", 300, 600, "--mode", "Lineart", "--threshold", "0", *crop)[0] == 0
assert check(b"P4", 300, 600, "--mode", "Lineart", "--threshold", "255", *crop)[0] == 255
check(b"P5", 300, 600, "--ambient", "--remove-background", "--ink", "Drop red", *crop)
# Exercise partial reads, including a single byte and non-row-aligned buffers.
scan("-T", "-x", "25.4", "-y", "25.4")
# The simulated device never presses START. Its virtual clock advances the full timeout.
timeout = subprocess.run(["scanimage", "-d", "fsu101:fixture", "--wait-for-button",
                          "--format=pnm"], env=env, capture_output=True, timeout=10)
assert timeout.returncode != 0 and not timeout.stdout, timeout.stderr
