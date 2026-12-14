#!/usr/bin/env python3
"""Write clangd compile commands from compiler arguments supplied by Make."""

import itertools
import json
from pathlib import Path
import sys
import tempfile


def main() -> None:
    # Compilation databases contain the working directory and compiler command
    # for each source file. Editors use them to resolve preprocessor options
    # without doing a build.
    directory = Path.cwd()
    database = directory / "compile_commands.json"
    entries = []
    # Make separates compiler groups with --. Within each group, --sources
    # separates the common compiler invocation from the list of source files.
    for separator, arguments in itertools.groupby(sys.argv[1:], lambda arg: arg == "--"):
        if separator:
            continue
        group = list(arguments)
        sources_index = group.index("--sources")
        compiler_arguments = group[:sources_index]
        # Emit one arguments array per source. Separate arguments avoid
        # quoting ambiguity on both supported host platforms.
        for source in group[sources_index + 1:]:
            entries.append({
                "directory": str(directory),
                "file": str(directory / source),
                "arguments": [*compiler_arguments, "-c", source],
            })

    # Write all JSON into a temporary file in the destination directory so the
    # editor can keep reading its current database until the new one is
    # complete.
    with tempfile.NamedTemporaryFile(
        mode="w", encoding="utf-8", dir=directory, delete=False
    ) as output:
        temporary_path = Path(output.name)
        json.dump(entries, output, indent=2)
        output.write("\n")
    # Replace the database after closing the temporary file, then remove
    # temporary leftovers even if the replacement fails.
    try:
        temporary_path.replace(database)
    finally:
        temporary_path.unlink(missing_ok=True)


# Run the command-line entry point when this helper is executed directly.
if __name__ == "__main__":
    main()
