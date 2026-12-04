#!/usr/bin/env python3
"""Exercise the real CLI against deterministic Python integer results."""
import math
import random
from pathlib import Path
import subprocess
import sys


SEED = 0x0CC0


def quotient(a, b):
    magnitude = abs(a) // abs(b)
    return -magnitude if (a < 0) != (b < 0) else magnitude


def samples():
    rng = random.Random(SEED)
    for _ in range(480):
        a, b = (rng.getrandbits(rng.choice((4, 8, 12, 16, 24, 32, 64, 128, 512, 2048)))
                * rng.choice((-1, 1)) for _ in range(2))
        yield f"({a})+({b})", a + b
        yield f"({a})-({b})", a - b
        yield f"({a})*({b})", a * b
        if b:
            q = quotient(a, b)
            yield f"({a})/({b})", q
            yield f"({a})%({b})", a - q * b
    for _ in range(40):
        a, b = rng.randint(-65535, 65535), rng.randrange(129)
        yield f"({a})^{b}", a ** b
    for bits in (2048, 2049, 3072, 4096):
        a, b = (rng.getrandbits(bits) | (1 << (bits - 1)) for _ in range(2))
        yield f"0x{a:x}*0x{b:x}", a * b
    for bits in (32, 64, 96, 128, 127 * 32, 128 * 32, 129 * 32):
        for delta in (-1, 0, 1):
            value = (1 << bits) + delta
            for literal in (str(value), hex(value), bin(value)):
                yield f"({literal})-({value})", 0
                yield f"-({literal})", -value
            dense = (1 << (bits + 1)) - 1
            yield f"{value} * {dense}", value * dense
            yield f"{value} * -0x100000001", value * -0x100000001
            yield f"{value} / {dense}", value // dense
            yield f"(-{value}) % {dense}", -(value % dense)
    for width, narrow in ((257, 17), (4097, 33), (4353, 137), (4609, 513)):
        a = (1 << width) | 1
        b = (1 << narrow) - 1
        yield f"(-0x{a:x}) * 0x{b:x}", -a * b
        for rem in (0, 1, b - 1):
            dividend = -(a * b + rem)
            yield f"({dividend}) / {b}", -a
            yield f"({dividend}) % {b}", -rem
    for zero in ("-0", "-0x0", "-0b0", "-(2^128-2^128)"):
        yield f"({zero}) * -5", 0
        yield f"({zero}) % -7", 0
    yield "20001!", "error: execution limit exceeded"
    yield "2^18446744073709551616", "error: execution limit exceeded"
    yield "(-1)^18446744073709551617", -1
    for n in (0, 1, 20, 21, 40, 160, 400):
        yield f"{n}!", math.factorial(n)
    for expression, answer in (
        ("(-3)!", "error: negative factorial operand"), ("-3!", -6), ("2^3!", 64), ("0^0", 1), ("-2^2", -4), ("(-2)^2", 4), ("2^3^2", 512),
        ("5/-2", -2), ("-5%-2", -1), ("-0", 0), ("5+0xFF-0b101-0o7", 248),
        ("0*(1/0)", "error: division by zero"), ("2^-1", "error: negative exponent"),
        ("(1+)", "error: malformed expression"), ("0x", "error: malformed expression"),
        ("1 2", "error: malformed expression"),
        ("(1/0)+(2^-1)", "error: division by zero"), ("(2^-1)+(1/0)", "error: negative exponent"),
        ("((((1+2)*3)+4)*5)", 65), ("(2^96)+(2^96)-(2^97)", 0),
    ):
        yield expression, answer


def main():
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/occu").resolve()
    print(f"Python integer oracle seed={SEED:#x}", flush=True)
    cases = list(samples())
    source = "\n".join(expression for expression, _ in cases) + "\n"
    for options in (("--mode", "native"), ("--mode", "hybrid"),
                    ("--mode", "lookup", "--table-bits", "4"),
                    ("--mode", "lookup", "--table-bits", "8"),
                    ("--mode", "lookup", "--table-bits", "12", "--memory-budget", "128M", "--startup", "aggressive")):
        result = subprocess.run([str(binary), *options, "--repl"],
                                input=source, text=True, capture_output=True, check=True)
        lines = result.stdout.splitlines()
        if len(lines) != len(cases):
            raise AssertionError(f"{options}: expected {len(cases)} lines, received {len(lines)}")
        for actual, (expression, expected) in zip(lines, cases):
            if actual != str(expected):
                raise AssertionError(f"{options} {expression}: {actual} != {expected}")
        print(f"{' '.join(options)}: {len(cases)} cases passed")


if __name__ == "__main__":
    main()
