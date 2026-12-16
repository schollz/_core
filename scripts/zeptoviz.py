"""Build and stage the same ZeptoViz variants advertised in the README."""
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from typing import NamedTuple


class Variant(NamedTuple):
    label: str
    frames: int
    suffix: str
    telemetry: bool = False

    def filename(self, tag, color):
        return f'zeptoviz_{tag}_{color}{self.suffix}.uf2'


COLORWAYS = ('aubergine', 'noche')
VARIANTS = (
    Variant('Normal', 441, ''),
    Variant('Low latency', 256, '_low_latency'),
    Variant('Visualizer', 441, '_visualizer', telemetry=True),
)


def check_build(build, color, variant):
    commands = json.loads((build / 'compile_commands.json').read_text())
    screen = next(c for c in commands if c['file'].endswith('/lib/zeptocore_screen.c'))
    flags = shlex.split(screen['command'])
    expected = {'-DZEPTOCORE_RP2354B=1', '-DZEPTOCORE_SCREEN=1', '-DLED_3_GPIO=43',
                '-DZEPTOCORE_ADC_BASE=40', f'-DSAMPLES_PER_BUFFER={variant.frames}',
                f'-DZEPTOCORE_SCREEN_NOCHE={int(color == "noche")}',
                f'-DZEPTOCORE_VISUALIZER={int(variant.telemetry)}'}
    missing = expected.difference(flags)
    if missing or '-DDO_OVERCLOCK=1' in flags:
        raise ValueError(f'{build}: expected a non-overclocked ZeptoViz build, missing {sorted(missing)}')
    binary = (build / '_core.bin').read_bytes()
    if not 0 < len(binary) <= 2 * 1024 * 1024 or (b'view=2,' in binary) != variant.telemetry:
        raise ValueError(f'{build}: invalid flash size or visualizer telemetry')


def stage(tag, destination):
    destination.mkdir(parents=True, exist_ok=True)
    for color in COLORWAYS:
        for variant in VARIANTS:
            target = f'zeptoviz-{color}' + ('_256' if variant.frames == 256 else '')
            output = target + ('_visualizer' if variant.telemetry else '')
            subprocess.run(['make', target, 'ZEPTOCORE_VISUALIZER=' + ('ON' if variant.telemetry else 'OFF')],
                           check=True)
            check_build(Path('build-' + output), color, variant)
            shutil.copyfile(output + '.uf2', destination / variant.filename(tag, color))


if __name__ == '__main__':
    stage(sys.argv[1], Path('dist'))
