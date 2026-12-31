"""Check CirSAT verdicts and input assignments against exhaustive evaluation."""

import argparse
import collections
import itertools
import random
import re
import subprocess
import tempfile
from pathlib import Path


CHECKS = {
    "default": [],
    "frontier verification": ["--check-frontier"],
}


def encode(number):
    """Encode an unsigned AIGER delta, least significant group first."""
    data = bytearray()
    while number >= 128:
        data.append(128 | (number & 127))
        number >>= 7
    data.append(number)
    return data


def create_case(index, rng):
    inputs = rng.randint(3, 8)
    gates = []

    def conjunction(a, b):
        gates.append(sorted((a, b), reverse=True))
        return 2 * (inputs + len(gates))

    def xor(a, b):
        return conjunction(conjunction(a, b ^ 1) ^ 1, conjunction(a ^ 1, b) ^ 1) ^ 1

    primary = list(range(2, 2 * inputs + 1, 2))

    def parity():
        nodes = primary[:]
        rng.shuffle(nodes)
        while len(nodes) > 1:
            nodes.insert(0, xor(nodes.pop(), nodes.pop()))
        return nodes[0]

    if index % 3 == 0:
        output = xor(parity(), parity())
        if index % 9 == 0:
            output ^= 1
    else:
        nodes = primary[:]
        for _ in range(rng.randint(8, 50)):
            a, b = rng.sample(nodes, 2)
            nodes.append(conjunction(a ^ rng.randrange(2), b ^ rng.randrange(2)))
        output = nodes[-1] ^ rng.randrange(2)

    header = f"aig {inputs + len(gates)} {inputs} 0 1 {len(gates)}\n{output}\n"
    data = bytearray(header.encode("ascii"))
    for number, (a, b) in enumerate(gates, inputs + 1):
        data += encode(2 * number - a) + encode(a - b)

    def evaluate(bits):
        values = [0] + list(bits)

        def literal(node):
            return values[node >> 1] ^ (node & 1)

        for a, b in gates:
            values.append(literal(a) & literal(b))
        return literal(output)

    return data, inputs, evaluate


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path(__file__).resolve().parents[1] / "build/cirsat")
    args = parser.parse_args()
    rng = random.Random(137)
    counts = collections.Counter()
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "case.aig"
        for index in range(720):
            data, inputs, evaluate = create_case(index, rng)
            path.write_bytes(data)
            sat = any(evaluate(bits) for bits in itertools.product((0, 1), repeat=inputs))
            expected = "SAT" if sat else "UNSAT"
            counts[expected] += 1
            for name, options in CHECKS.items():
                command = [str(args.binary), "solve", str(path), "--verbose"] + options
                result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                        timeout=5, universal_newlines=True)
                answers = re.findall(r"^(SAT|UNSAT)$", result.stdout, re.MULTILINE)
                model = re.findall(r"^Input (\d+): ([01])$", result.stdout, re.MULTILINE)
                valid = result.returncode == 0 and answers == [expected]
                if sat:
                    valid = (valid and [int(i) for i, _ in model] == list(range(inputs))
                             and evaluate(int(bit) for _, bit in model))
                if not valid:
                    raise SystemExit(f"Case {index} ({name}) expected {expected}\n{result.stdout}")
    print(f"Passed {sum(counts.values()) * len(CHECKS)} checks "
          f"on {counts['SAT']} SAT and {counts['UNSAT']} UNSAT circuits.")


if __name__ == "__main__":
    main()
