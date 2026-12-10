import sys
from pathlib import Path
config, saved = map(Path, sys.argv[1:])
values = dict(line.split('=', 1) for line in saved.read_text().splitlines() if '=' in line)
lines = config.read_text().splitlines()
config.write_text('\n'.join(k + '=' + values[k] if (k := line.split('=', 1)[0]) in values else line for line in lines) + '\n')
