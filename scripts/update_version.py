#!/usr/bin/env python3
"""Update release references and increment the Rack plugin revision."""
import argparse
import json
import re
import subprocess
from pathlib import Path

from release_target import version_parts
import zeptoviz

ROOT = Path(__file__).resolve().parents[1]
CURRENT_PATHS = (
    'README.md', '.github/ISSUE_TEMPLATE/ectocore-freezing.md',
    'core/src/server/server.go', 'core/src/server/static/index.html',
    'lib/midi_comm.h', 'lib/zeptocore.h', 'test/midi/test_midi.c',
)
# These are deliberately historical, synthetic release fixtures. Current-version
# assertions (such as test/midi/test_midi.c) belong in CURRENT_PATHS instead.
HISTORICAL_PATHS = {
    'sample-manager/Tests/test_release.py', 'test/rack/test_release.py',
    'test/release/test_release.py',
}
RACK_START = '<!-- rack-downloads:start -->'
RACK_END = '<!-- rack-downloads:end -->'
ZEPTOVIZ_START = '<!-- zeptoviz-downloads:start -->'
ZEPTOVIZ_END = '<!-- zeptoviz-downloads:end -->'
RACK_PLATFORMS = (
    ('macOS (Apple Silicon)', 'mac-arm64'), ('macOS (Intel)', 'mac-x64'),
    ('Windows (x64)', 'win-x64'), ('Linux (x86_64)', 'lin-x64'),
)


def zeptoviz_downloads(version):
    tag = 'v' + version
    base = f'https://github.com/schollz/_core/releases/download/{tag}'
    headers = ['Colorway', *(variant.label for variant in zeptoviz.VARIANTS)]
    rows = [ZEPTOVIZ_START, '| ' + ' | '.join(headers) + ' |', '| --- ' * len(headers) + '|']
    for color in zeptoviz.COLORWAYS:
        links = [f'[{tag} UF2]({base}/{variant.filename(tag, color)})'
                 for variant in zeptoviz.VARIANTS]
        rows.append(f'| {color.title()} | ' + ' | '.join(links) + ' |')
    return '\n'.join([*rows, ZEPTOVIZ_END])


def rack_downloads(root, version, plugin=None):
    if plugin is None:
        plugin = json.loads((root / 'rack/plugin.json').read_text())
    if not re.fullmatch(r'[A-Za-z0-9_-]+', plugin['slug']):
        raise ValueError('Invalid Rack plugin slug')
    if not re.fullmatch(r'2\.[0-9]+\.[0-9]+(?:[-+][A-Za-z0-9.-]+)?', plugin['version']):
        raise ValueError('Expected a Rack 2 plugin version')
    rows = [RACK_START, '| Platform | Download |', '| --- | --- |']
    for label, platform in RACK_PLATFORMS:
        filename = f"{plugin['slug']}-{plugin['version']}-{platform}.zip"
        url = f'https://github.com/schollz/_core/releases/download/v{version}/{filename}'
        rows.append(f"| {label} | [v{plugin['version']} ZIP]({url}) |")
    return '\n'.join([*rows, RACK_END])


def next_rack_version(version):
    match = re.fullmatch(r'2\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)', version)
    if not match:
        raise ValueError('Automatic Rack bumps require a stable 2.MINOR.REVISION version')
    return f'2.{match.group(1)}.{int(match.group(2)) + 1}'


def version_pattern(version):
    # Allow v/z prefixes and filename suffixes, but not other numeric versions.
    return re.compile(r'(?<![0-9.])' + re.escape(version) + r'(?![0-9]|\.[0-9])')


def planned_updates(root, version):
    old = (root / 'VERSION').read_text().strip()
    if version_parts(version) <= version_parts(old):
        raise ValueError('New version must be greater than the current version')
    pattern = version_pattern(old)
    updates = {'VERSION': version + '\n'}
    plugin_text = (root / 'rack/plugin.json').read_text()
    plugin = json.loads(plugin_text)
    rack_version = next_rack_version(plugin['version'])
    # Preserve the manifest's layout and all other fields.
    updates['rack/plugin.json'] = re.sub(
        r'("version"\s*:\s*)"' + re.escape(plugin['version']) + r'"',
        lambda match: match.group(1) + json.dumps(rack_version), plugin_text, count=1,
    )
    # VCV reads the root file directly, including from historical Git commits.
    updates['plugin.json'] = updates['rack/plugin.json']
    plugin['version'] = rack_version
    for path in CURRENT_PATHS:
        text = (root / path).read_text()
        if not pattern.search(text):
            raise ValueError(f'{path} has no current-version reference ({old})')
        updates[path] = pattern.sub(version, text)
    readme = updates['README.md']
    for name, start, end, table in (
        ('Rack', RACK_START, RACK_END, rack_downloads(root, version, plugin)),
        ('ZeptoViz', ZEPTOVIZ_START, ZEPTOVIZ_END, zeptoviz_downloads(version)),
    ):
        if readme.count(start) != 1 or readme.count(end) != 1 or readme.index(end) < readme.index(start):
            raise ValueError(f'README must contain one marked {name} downloads table')
        before, rest = readme.split(start)
        _, after = rest.split(end)
        readme = before + table + after
    updates['README.md'] = readme
    tracked = subprocess.check_output(['git', 'ls-files', '-z'], cwd=root).decode().split('\0')
    missed = []
    for path in tracked:
        if not path or path in HISTORICAL_PATHS:
            continue
        try:
            data = (root / path).read_bytes()
            if b'\0' in data:
                continue
            text = updates.get(path, data.decode('utf-8'))
        except UnicodeDecodeError:
            continue
        if pattern.search(text):
            missed.append(path)
    if missed:
        raise ValueError('Unhandled old release version in: ' + ', '.join(missed))
    return updates


def update(root, version, check=False):
    updates = planned_updates(root, version)
    if not check:
        for path, text in updates.items():
            (root / path).write_text(text)
    return updates


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('version')
    parser.add_argument('--check', action='store_true', help='Validate and preview without changing files')
    args = parser.parse_args()
    try:
        updates = update(ROOT, args.version, args.check)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, str(error) + '\n')
    print(('Would update' if args.check else 'Updated') + ': ' + ', '.join(updates))
    print('Rack version: ' + json.loads(updates['rack/plugin.json'])['version'])


if __name__ == '__main__':
    main()
