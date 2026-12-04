#!/usr/bin/env python3
"""Small end-to-end pack tests. No generated file exceeds a few kilobytes."""
import hashlib
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile


def main():
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/occu").resolve()

    def run(*args, source=None, status=0):
        result = subprocess.run([str(binary), *map(str, args)], input=source,
                                text=True, capture_output=True)
        if result.returncode != status:
            raise AssertionError((args, result.returncode, result.stdout, result.stderr))
        return result.stdout

    def check(path, bits, inputs, wrapping=False, signed=False, budget="64K"):
        n = 1 << bits
        cases = []
        for a, b in inputs:
            for operator in ("+", "-", "*", "/", "%"):
                if operator in ("/", "%") and b == 0:
                    answer = "error: division by zero"
                elif operator == "%" and wrapping:
                    answer = "error: arithmetic pack does not support this operation or precision"
                else:
                    if operator in ("/", "%"):
                        q = abs(a) // abs(b) * (-1 if (a < 0) != (b < 0) else 1)
                        answer = q if operator == "/" else a - q * b
                    else:
                        answer = {"+": a + b, "-": a - b, "*": a * b}[operator]
                    if wrapping:
                        answer %= n
                        if signed and answer >= n // 2:
                            answer -= n
                cases.append((f"({a}){operator}({b})", str(answer)))
        output = run("--load-pack", path, "--precision", bits, "--mode", "lookup",
                     "--pack-memory-budget", budget, "--repl",
                     source="\n".join(expr for expr, _ in cases) + "\n").splitlines()
        assert len(output) == len(cases), (len(output), len(cases))
        for actual, (expr, expected) in zip(output, cases):
            assert actual == expected, (path, expr, actual, expected)

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for encoding in ("dense", "packed", "triangular", "chunk", "block"):
            dest = root / f"{encoding}.bin"
            run("--generate-pack", "--bits", 3, "--encoding", encoding, "--output", dest)
            assert "checksum verified" in run("--verify-pack", dest)
            check(dest, 3, ((a, b) for a in range(8) for b in range(8)),
                  budget="0" if encoding == "packed" else "64K")
        rng = random.Random(354)
        check(root / "triangular.bin", 3,
              [(rng.randrange(-(1 << 64) + 1, 1 << 64),
                rng.randrange(-(1 << 64) + 1, 1 << 64)) for _ in range(250)])
        signed = root / "signed.bin"
        run("--generate-pack", "--bits", 3, "--signed", "--encoding", "triangular", "--output", signed)
        check(signed, 3, ((a, b) for a in range(-4, 4) for b in range(-4, 4)), signed=True)
        wrap = root / "wrap.bin"
        run("--generate-pack", "--bits", 3, "--signed", "--result", "wrap", "--output", wrap)
        check(wrap, 3, ((a, b) for a in range(-4, 4) for b in range(-4, 4)),
              signed=True, wrapping=True)
        individual = root / "individual"
        run("--generate-pack", "--bits", 3, "--operator", "mul", "--pack-directory", individual)
        generated = individual / "3bit" / "mul.bin"
        assert generated.is_file(), f"generator did not create {generated}"
        listing = run("--list-packs", "--pack-directory", individual)
        assert str(generated) in listing, f"pack discovery omitted {generated}: {listing!r}"
        assert run("--pack-directory", individual, "--precision", 3, "--mode", "lookup", "7*6") == "42\n"
        assert "does not support" in run("--pack-directory", individual, "--precision", 3,
                                          "--mode", "lookup", "7+6", status=1)
        good = root / "triangular.bin"
        corrupt = root / "corrupt.bin"
        raw = bytearray(good.read_bytes())
        raw[-1] ^= 1
        corrupt.write_bytes(raw)
        assert "corrupted" in run("--verify-pack", corrupt, status=1)
        assert "corrupted" in run("--load-pack", corrupt, "--precision", 3, "--mode", "lookup", "3*4", status=1)
        raw[56:64] = b"\xff" * 8
        corrupt.write_bytes(raw)
        assert "corrupted" in run("--inspect-pack", corrupt, status=1)
        recovered = root / "recovered.bin"
        shutil.copyfile(good, Path(str(recovered) + ".part"))
        assert "Recovered" in run("--generate-pack", "--bits", 3, "--encoding", "triangular",
                                   "--output", recovered, "--recover")
        assert hashlib.sha256(good.read_bytes()).digest() == hashlib.sha256(recovered.read_bytes()).digest()
        output = run("--pack-directory", individual, "--repl",
                     source=":mode lookup\n:precision 3\n3*4\n:unload mul.bin\n3*4\n")
        assert output.splitlines() == ["12", "error: arithmetic pack does not support this operation or precision"]
        assert "file_bytes 3377699720528032" in run("--estimate-pack", "--bits", 24, "--result", "wrap")
        assert "exceeds" in run("--generate-pack", "--bits", 16, "--output", root / "large.bin", status=1)
        assert not (root / "large.bin.part").exists()
    print("OAP encoding, strict arithmetic, buffered reads, mapping, discovery, recovery and corruption tests passed")


if __name__ == "__main__":
    main()
