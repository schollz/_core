from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def test_palette(directory, color):
    print(f'Testing {color}', flush=True)
    exe = str(Path(directory) / 'screen')
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-O1', '-g',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    f'-DZEPTOCORE_SCREEN_NOCHE={int(color == "noche")}',
                    '-DZEPTOCORE_SCREEN=1', '-DCORE_MIDI_TRANSPORT=1', '-Itest/screen', '-Itest/bank_metadata', '-Ilib',
                    'test/screen/test_screen.c', '-o', exe], cwd=root, check=True)
    out = root / 'artifacts/zeptocore-screen' / f'{color}.ppm'
    out.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([exe, str(out)], cwd=root, check=True)


with tempfile.TemporaryDirectory() as directory:
    for color in ('aubergine', 'noche'):
        test_palette(directory, color)
