"""Restrict registrar scenarios to their disposable founders and owner."""

import re
import time


def validate_scenario(scenario):
    guild = scenario.get('qaGuildFounders') is True
    arena = scenario.get('qaArenaFounders') is True
    if (guild == arena or scenario.get('qaPeer') is not True or scenario.get('qaGm') is not False
            or scenario.get('qaAuctionFixture') or scenario.get('qaLevel') != 80 or scenario.get('peerLevel') != 80):
        raise RuntimeError('Expected one charter and ordinary disposable participants')
    kind = 'Guild' if guild else 'Arena'
    size = 10 if guild else scenario.get('qaArenaTeamSize')
    if (type(size) is not int or (arena and size not in (3, 5))
            or scenario.get('qa' + kind) is not True or scenario.get('qaArena' if guild else 'qaGuild')
            or type(scenario.get('qaExtraPeers')) is not int or scenario['qaExtraPeers'] != size - 2):
        raise RuntimeError('Expected the exact signer count for the selected charter')
    if any('qa' + kind + field in scenario for field in ('FounderGuids', 'MemberGuids', 'Id', 'Name')):
        raise RuntimeError('Only the fixture driver can supply registration identities')
    return kind


def require_no_membership(peer, kind, guids, team):
    ids = ','.join(map(str, guids))
    owner = guids[0]
    if kind == 'Guild':
        query = (f'SELECT guildid FROM idlewow_characters.guild WHERE guildid={team} OR leaderguid={owner}; '
                 f'SELECT guildid FROM idlewow_characters.guild_member WHERE guildid={team} OR guid IN ({ids});')
    else:
        query = (f'SELECT arenaTeamId FROM idlewow_characters.arena_team WHERE arenaTeamId={team} OR captainGuid={owner}; '
                 f'SELECT arenaTeamId FROM idlewow_characters.arena_team_member WHERE arenaTeamId={team} OR guid IN ({ids});')
    # The world can acknowledge disband before its transaction becomes visible.
    # Retry only this read, never the disband request.
    for attempt in range(21):
        if not snapshot(peer, query):
            return
        if not team or attempt == 20:
            break
        time.sleep(0.25)
    raise RuntimeError('All participants must be outside their team before character cleanup')


def snapshot(peer, query):
    rows = peer.sql(query + "\nSELECT 'founder_read_complete';")
    if not rows or rows[-1] != ['founder_read_complete']:
        raise RuntimeError('Incomplete charter verification snapshot')
    return rows[:-1]


def verify_all(peer, fixture, kind):
    size = 10 if kind == 'Guild' else fixture['qaArenaTeamSize']
    if kind not in ('Arena', 'Guild') or (kind == 'Arena' and size not in (3, 5)):
        raise RuntimeError('Invalid team configuration')
    signers = [fixture['secondary'], *fixture['extras']]
    leader = int(fixture['guid'])
    if len(signers) != size - 1 or not leader or any(s.get('masterGuid') != leader or
            s.get('qaPreserve' + kind + 'Founder') is not True for s in signers):
        raise RuntimeError('The expected founder set changed')
    actors = [fixture, *signers]
    guids = [int(a['guid']) for a in actors]
    accounts = [int(a['accountId']) for a in actors]
    if min(*accounts, *guids) < 1 or len(set(guids)) != size or len(set(accounts)) != size:
        raise RuntimeError('Every founder must have a distinct character and account')
    for actor, account in zip(actors, accounts):
        if (actor.get('closed') or not re.fullmatch(r'Uiq[a-z]+', actor['character']) or
                peer.owned_account(actor) != account):
            raise RuntimeError('Lost ownership of a founder account')
    ids = ','.join(map(str, guids))
    accounts_csv = ','.join(map(str, accounts))
    rows = snapshot(peer, 'SELECT guid,account,name,online FROM idlewow_characters.characters '
                    f'WHERE guid IN ({ids}) OR account IN ({accounts_csv});')
    expected = [[str(guid), str(account), actor['character'], '0']
                for actor, guid, account in zip(actors, guids, accounts)]
    if sorted(rows) != sorted(expected):
        raise RuntimeError('A founder is online or has an unexpected identity')
    return guids


def disband(peer, fixture, fixture_path, name, tool, kind):
    for actor in [fixture, fixture['secondary'], *fixture['extras']]:
        peer.wait_offline(int(actor['guid']), int(actor['accountId']))
    guids = verify_all(peer, fixture, kind)
    leader = guids[0]
    prefix = 'qa' + kind
    if fixture[prefix + 'FounderGuids'] != guids[1:]:
        raise RuntimeError('Signer list changed after preparation')
    label = 'QA UI ' if kind == 'Guild' else 'QA Arena '
    expected_name = label + ''.join(chr(97 + int(d, 16)) for d in fixture['token'][:8])
    if not re.fullmatch(label + '[a-p]{8}', expected_name) or expected_name != fixture[prefix + 'Name']:
        raise RuntimeError('The charter name does not match the test run')
    ids = ','.join(map(str, guids))
    if kind == 'Guild':
        groups = snapshot(peer, f'SELECT guildid,name FROM idlewow_characters.guild WHERE leaderguid={leader};')
        table, field = 'guild_member', 'guildid'
    else:
        groups = snapshot(peer, f'SELECT arenaTeamId,name,type FROM idlewow_characters.arena_team WHERE captainGuid={leader};')
        table, field = 'arena_team_member', 'arenaTeamId'
    if groups:
        if len(groups) != 1 or groups[0][1] != expected_name:
            raise RuntimeError('Refusing to disband an unrelated team')
        team = int(groups[0][0])
        if team <= 0 or (kind == 'Arena' and int(groups[0][2]) != len(guids)):
            raise RuntimeError('Team size or identity mismatch')
        rows = snapshot(peer, f'SELECT {field},guid FROM idlewow_characters.{table} '
                        f'WHERE guid IN ({ids}) OR {field}={team};')
        actual = sorted(int(row[1]) for row in rows)
        # Both registrations can be interrupted between server-side AddMember calls.
        if (leader not in actual or len(set(actual)) != len(rows) or not set(actual).issubset(guids)
                or any(int(row[0]) != team for row in rows)):
            raise RuntimeError('Refusing to disband with an unexpected roster')
        fixture[prefix + 'Id'] = team
        fixture[prefix + 'MemberGuids'] = actual
        peer.write_json(fixture_path, fixture)
        tool(fixture, 'disband' if kind == 'Guild' else 'disband_arena', name)
        peer.wait_offline(leader, int(fixture['accountId']))
    team = int(fixture.get(prefix + 'Id', 0))
    require_no_membership(peer, kind, guids, team)
    fixture[prefix + 'DisbandVerified'] = bool(team)
    fixture['qaFounderCleanupReady'] = True
    peer.write_json(fixture_path, fixture)
