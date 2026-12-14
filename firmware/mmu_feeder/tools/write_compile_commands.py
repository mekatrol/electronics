#!/usr/bin/env python3
"""Write clangd compile commands from compiler arguments supplied by Make."""

import itertools
import json
from pathlib import Path
import sys
import tempfile


def main() -> None:
    directory = Path.cwd()
    database = directory / "compile_commands.json"
    entries = []
    for separator, arguments in itertools.groupby(sys.argv[1:], lambda arg: arg == "--"):
        if separator:
            continue
        group = list(arguments)
        sources_index = group.index("--sources")
        compiler_arguments = group[:sources_index]
        for source in group[sources_index + 1:]:
            entries.append({
                "directory": str(directory),
                "file": str(directory / source),
                "arguments": [*compiler_arguments, "-c", source],
            })

    with tempfile.NamedTemporaryFile(
        mode="w", encoding="utf-8", dir=directory, delete=False
    ) as output:
        temporary_path = Path(output.name)
        json.dump(entries, output, indent=2)
        output.write("\n")
    try:
        temporary_path.replace(database)
    finally:
        temporary_path.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
