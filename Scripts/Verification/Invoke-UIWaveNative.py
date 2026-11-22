"""Coordinate native routes and real client restarts on a disposable QA account.

Uses the host's existing primary lifecycle/cleanup helper. No credentials or
database rows are copied into the evidence directory.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

from native_client_log import inspect_client_log


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(r'D:\Games\idle_wow'))
    parser.add_argument('--spec', required=True, type=Path)
    parser.add_argument('--restart-spec', action='append', default=[], type=Path)
    parser.add_argument('--addon-dir', action='append', default=[], type=Path)
    parser.add_argument('--isolated-fixture', action='store_true',
                        help='Use a separate owned account receipt named for this evidence run')
    parser.add_argument('--retain-on-failure', action='store_true',
                        help='Keep an offline isolated character after a failed native run for replay recovery')
    parser.add_argument('--resume-slot',
                        help='Run these steps on an explicitly retained isolated character')
    parser.add_argument('--baseline-approval', help=argparse.SUPPRESS)  # Older launch commands pass this option.
    parser.add_argument('--name', required=True)
    args = parser.parse_args()
    if not re.fullmatch(r'[A-Za-z0-9_-]+', args.name) or len(args.restart_spec) > 3:
        raise RuntimeError('A bounded route and a unique evidence name are required')
    if args.retain_on_failure and not args.isolated_fixture:
        raise RuntimeError('Recovery retention requires an independent fixture slot')
    if args.resume_slot and (not args.isolated_fixture or args.addon_dir
                             or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}', args.resume_slot)):
        raise RuntimeError('Recovery must name an independent fixture slot and cannot add addons')
    root = args.root.resolve()
    output = root / 'logs/wowunreal-ui-wave' / args.name
    if output.exists():
        raise RuntimeError('Use a new evidence name')
    module_spec = importlib.util.spec_from_file_location(
        'owned_primary', root / 'scripts/test-wowunreal-ui-primary.py')
    primary = importlib.util.module_from_spec(module_spec)
    module_spec.loader.exec_module(primary)
    slot = args.resume_slot or args.name
    if args.isolated_fixture:
        primary.select_fixture_slot(slot)
    peer = primary.peer
    previous = peer.read_json(primary.FIXTURE)
    if args.resume_slot:
        if not previous or previous.get('closed') or not previous.get('guid') or not previous.get('accountId'):
            raise RuntimeError('The named recovery fixture is unavailable')
        recovery = peer.read_json(root / 'logs/wowunreal-ui-wave' / slot / 'recovery.json')
        if not recovery or recovery.get('fixtureSlot') != slot:
            raise RuntimeError('The named fixture was not retained for recovery')
    elif primary.FIXTURE.exists() and (not previous or not previous.get('closed') or not previous.get('restored')):
        raise RuntimeError('The previous disposable QA account still needs cleanup')
    specs = [args.spec.resolve(), *(p.resolve() for p in args.restart_spec)]
    spec_hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in specs}
    for spec in specs:
        value = peer.read_json(spec)
        if not value or not isinstance(value.get('steps'), list):
            raise RuntimeError('Every route requires a steps list')
        reward = value.get('qaVerifyQuestReward', 0)
        if type(reward) is not int or not 0 <= reward <= 1000000:
            raise RuntimeError('Invalid quest ID for reward verification')
    exe = root / 'runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe'
    exe_hash = hashlib.sha256(exe.read_bytes()).hexdigest()
    if args.resume_slot:
        expected_dir = root / 'runtime/private' / ('wowunreal-ui-primary-' + previous['token'])
        if recovery.get('runtimeSha256') != exe_hash or Path(previous['userDir']).resolve() != expected_dir.resolve() \
                or peer.owned_account(previous) != previous['accountId']:
            raise RuntimeError('The retained fixture or installed executable no longer matches its recovery receipt')
        peer.wait_offline(previous['guid'], previous['accountId'])
        if peer.sql('SELECT COUNT(*) FROM idlewow_characters.characters WHERE online<>0;') != [['0']]:
            raise RuntimeError('Recovery requires an empty realm')
    output.mkdir(parents=True)
    runs = []
    finished_runs = []
    original_cleanup = primary.cleanup
    installed = []
    removed_addons = []

    def install_addons() -> None:
        config = peer.read_json(root / 'runtime/client-wowunreal/idle-wow.json')
        addons_root = (Path(config['DataPath']) / 'Interface/AddOns').resolve()
        for source in args.addon_dir:
            source = source.resolve()
            if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*', source.name) \
                    or not (source / (source.name + '.toc')).is_file():
                raise RuntimeError('A named custom QA addon with its matching TOC is required')
            destination = addons_root / source.name
            if destination.exists() or destination.is_symlink():
                raise RuntimeError('QA addon destination already exists; existing files preserved')
            files = sorted(p for p in source.rglob('*') if p.is_file())
            if any(p.is_symlink() or p.suffix.lower() not in ('.lua', '.toc', '.xml') for p in files):
                raise RuntimeError('QA addon must contain only authored Lua, TOC and XML files')
            destination.mkdir(parents=True)
            owned = {'directory': destination, 'files': []}
            installed.append(owned)
            for file in files:
                target = destination / file.relative_to(source)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(file, target)
                owned['files'].append((target, hashlib.sha256(target.read_bytes()).hexdigest()))

    def remove_addons() -> None:
        for addon in reversed(installed):
            directory = addon['directory']
            expected = {path for path, _ in addon['files']}
            actual = {p for p in directory.rglob('*') if p.is_file()}
            if actual != expected or any(hashlib.sha256(p.read_bytes()).hexdigest() != h
                                         for p, h in addon['files']):
                raise RuntimeError('QA addon contents changed; files preserved for review')
            for path, _ in addon['files']:
                path.unlink()
            for child in sorted((p for p in directory.rglob('*') if p.is_dir()),
                                key=lambda p: len(p.parts), reverse=True):
                child.rmdir()
            directory.rmdir()
            removed_addons.append(str(directory))

    def record_run(run: Path) -> dict:
        report = peer.read_json(run / 'probe.json')
        completed = report.get('completedSteps') if isinstance(report, dict) else None
        if type(completed) is not int or completed < 0:
            completed = None
        evidence = {
            'run': str(run), 'steps': completed, 'completedSteps': completed,
            'stepsPassed': completed is not None and report.get('passed') is True,
            'clientLog': inspect_client_log(run / 'client.log'),
        }
        runs.append(evidence)
        return evidence

    def capture_evidence(evidence: dict, index: int) -> None:
        if not evidence['stepsPassed']:
            raise RuntimeError('A native route failed; inspect its probe report')
        run = Path(evidence['run'])
        captures = output / f'captures-{index}.json'
        subprocess.run([str(peer.PWSH), '-NoLogo', '-NoProfile', '-File',
                        str(root / 'logs/wowunreal-ui-completion/Test-Captures.ps1'),
                        '-RunPath', str(run), '-ReportPath', str(captures)], check=True,
                       creationflags=subprocess.CREATE_NO_WINDOW)
        evidence['captures'] = str(captures)
        image_check = peer.read_json(specs[index]).get('qaImageCheck')
        if image_check:
            report = output / f'gameplay-pixels-{index}.json'
            subprocess.run([str(peer.PWSH), '-NoProfile', '-File',
                            str(Path(__file__).with_name('Test-GameplayCapture.ps1')),
                            '-Case', image_check, '-RunPath', str(run), '-ReportPath', str(report),
                            '-ScenarioPath', str(specs[index])],
                           check=True, creationflags=subprocess.CREATE_NO_WINDOW)
            evidence['gameplayPixels'] = str(report)
        if peer.read_json(specs[index]).get('qaVerifyUnitPortraits'):
            portraits = output / f'portraits-{index}.json'
            subprocess.run([str(peer.PWSH), '-NoProfile', '-File',
                            str(Path(__file__).with_name('Test-UnitPortraitCapture.ps1')),
                            '-RunPath', str(run), '-ReportPath', str(portraits)], check=True,
                           creationflags=subprocess.CREATE_NO_WINDOW)
            evidence['portraits'] = str(portraits)
        finished_runs.append(evidence)

    def finish_with_restarts(fixture: dict, name: str, resume: bool = False) -> None:
        retained = False
        try:
            if not resume:
                if not fixture.get('lastRun'):
                    if fixture.get('manifest'):
                        owned = peer.read_json(Path(fixture['manifest']))
                        if owned:
                            record_run(Path(owned['output']))
                    return
                capture_evidence(record_run(Path(fixture['lastRun'])), 0)
            first = 0 if resume else 1
            for index, path in enumerate(specs[first:], first):
                if hashlib.sha256(exe.read_bytes()).hexdigest() != exe_hash:
                    raise RuntimeError('Executable changed before native restart')
                peer.wait_offline(fixture['guid'], fixture.get('accountId'))
                scenario = peer.read_json(path)
                reward = scenario.get('qaVerifyQuestReward', 0)
                if reward:
                    before = primary.read_quest_reward(fixture['guid'], fixture['accountId'], reward)
                scenario['character'] = fixture['character']
                generated = output / f'restart-{index}.json'
                manifest = output / f'restart-{index}-process.json'
                peer.write_json(generated, scenario)
                fixture['manifest'] = str(manifest)
                peer.write_json(primary.FIXTURE, fixture)
                try:
                    with (output / f'restart-{index}-console.log').open('w', encoding='utf-8') as log:
                        result = subprocess.run([str(peer.PWSH), '-NoLogo', '-NoProfile', '-File',
                            str(root / 'scripts/test-wowunreal-gameplay.ps1'), '-RequireEmptyRealm',
                            '-StepsFile', str(generated), '-ProcessManifest', str(manifest),
                            '-UserDir', fixture['userDir'], '-Width', str(scenario.get('width', 1280)),
                            '-Height', str(scenario.get('height', 900)),
                            *(['-NetworkTrace'] if scenario.get('networkTrace') else [])], stdout=log,
                            stderr=subprocess.STDOUT, timeout=850, creationflags=subprocess.CREATE_NO_WINDOW)
                finally:
                    owned = peer.read_json(manifest)
                    if owned:
                        fixture['lastRun'] = owned['output']
                        peer.write_json(primary.FIXTURE, fixture)
                        evidence = record_run(Path(owned['output']))
                if result.returncode or not owned:
                    raise RuntimeError('Restart route failed; inspect its console and probe reports')
                capture_evidence(evidence, index)
                if reward:
                    peer.wait_offline(fixture['guid'], fixture['accountId'])
                    after = primary.read_quest_reward(fixture['guid'], fixture['accountId'], reward)
                    peer.write_json(Path(owned['output']) / 'quest-xp-server.json', {
                        'questId': reward, 'before': before, 'after': after,
                    })
                    if before['rewarded'] or not after['rewarded']:
                        raise RuntimeError(f'Quest {reward} did not become rewarded during the restart route')
            if args.retain_on_failure and any(run['clientLog']['status'] != 'clean' for run in runs):
                raise RuntimeError('Client log verification failed; inspect the native index')
        except Exception:
            last_run = fixture.get('lastRun')
            if args.retain_on_failure and last_run and (Path(last_run) / 'probe.json').is_file():
                primary.stop_owned_client(fixture)
                account = peer.owned_account(fixture)
                if account == fixture.get('accountId') and fixture.get('guid'):
                    peer.wait_offline(fixture['guid'], account)
                    peer.write_json(output / 'recovery.json', {
                        'fixtureSlot': slot,
                        'runtimeSha256': exe_hash,
                        'lastRun': last_run,
                        'finishedRuns': finished_runs,
                    })
                    retained = True
                    print(f'Owned fixture retained offline in isolated slot {slot}', flush=True)
            raise
        finally:
            # The original helper waits for logout, verifies registration ownership,
            # deletes only this fixture and removes its credentials.
            if not retained:
                original_cleanup(fixture, name)

    workflow_verified = False
    try:
        if args.resume_slot:
            finish_with_restarts(previous, args.name, resume=True)
            result = 0
        else:
            primary.cleanup = finish_with_restarts
            argv = sys.argv
            try:
                install_addons()
                sys.argv = [str(primary.__file__), '--steps', str(specs[0]), '--name', args.name,
                            *(['--fixture-slot', slot] if args.isolated_fixture else [])]
                result = primary.main()
            finally:
                sys.argv = argv
                primary.cleanup = original_cleanup
                remove_addons()
        if hashlib.sha256(exe.read_bytes()).hexdigest() != exe_hash:
            raise RuntimeError('Executable changed during verification')
        if any(hashlib.sha256(p.read_bytes()).hexdigest() != spec_hashes[str(p)] for p in specs):
            raise RuntimeError('Replay specification changed during verification')
        workflow_verified = result == 0
    finally:
        fixture = peer.read_json(primary.FIXTURE)
        closed = bool(fixture and fixture.get('closed') and fixture.get('restored'))
        credentials_removed = bool(fixture and fixture.get('userDir') and not fixture.get('password')
                                   and not (Path(fixture['userDir']) / 'Saved/WowCredentials.json').exists())
        all_runs_recorded = len(runs) == len(specs)
        steps_passed = all_runs_recorded and all(run['stepsPassed'] for run in runs)
        log_statuses = {run['clientLog']['status'] for run in runs}
        log_status = 'unknown'
        if 'errors' in log_statuses:
            log_status = 'errors'
        elif all_runs_recorded and log_statuses == {'clean'}:
            log_status = 'clean'
        passed = workflow_verified and closed and credentials_removed and steps_passed and log_status == 'clean'
        index = output / 'index.json'
        peer.write_json(index, {
            'passed': passed, 'sha256': exe_hash, 'runs': runs,
            'completedSteps': sum(run['completedSteps'] or 0 for run in runs),
            'stepsPassed': steps_passed, 'clientLogStatus': log_status,
            'specs': [{'path': str(p), 'sha256': spec_hashes[str(p)]} for p in specs],
            'ownedFixturesClosed': closed, 'credentialsRemoved': credentials_removed,
            'fullClientRestarts': max(0, len(runs) - (0 if args.resume_slot else 1)),
            'customQaAddonsRemoved': list(reversed(removed_addons)),
        })
    if not workflow_verified or not closed or not credentials_removed:
        raise RuntimeError('Native verification/owned cleanup failed')
    print(json.dumps({'passed': passed, 'clientLogStatus': log_status, 'evidence': str(index)}))
    return 0 if passed else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as error:
        print(f'UI wave verification stopped: {error}', file=sys.stderr)
        sys.exit(1)
