"""Stand-alone receipt and ownership tests. No real accounts or database needed."""

import unittest
from unittest.mock import Mock, patch

import native_charter_founders as guard


class CharterOwnership(unittest.TestCase):
    def fixture(self, size):
        kind = 'Guild' if size == 10 else 'Arena'
        group = {'qa' + kind: True, 'qa' + kind + 'Founders': True, 'qaPeer': True,
                 'qaGm': False, 'qaExtraPeers': size - 2, 'qaLevel': 80, 'peerLevel': 80}
        if kind == 'Arena':
            group['qaArenaTeamSize'] = size
        self.assertEqual(guard.validate_scenario(group), kind)
        actors = [dict(guid=10+i, accountId=50+i, character='Uiqtest'+chr(97+i)) for i in range(size)]
        for actor in actors[1:]:
            actor['masterGuid'] = 10
            actor['qaPreserve' + kind + 'Founder'] = True
        group.update(actors[0], secondary=actors[1], extras=actors[2:], token='0'*32)
        group['qa' + kind + 'Name'] = ('QA UI ' if kind == 'Guild' else 'QA Arena ') + 'a'*8
        group['qa' + kind + 'FounderGuids'] = [a['guid'] for a in actors[1:]]
        peer = Mock()
        peer.owned_account.side_effect = lambda a: a['accountId']
        peer.sql.side_effect = [
            [[str(a['guid']), str(a['accountId']), a['character'], '0'] for a in actors] + [['founder_read_complete']],
            [['7', group['qa' + kind + 'Name'], str(size)], ['founder_read_complete']],
            [['7', str(a['guid'])] for a in actors] + [['founder_read_complete']],
            [['founder_read_complete']],
        ]
        return peer, group, kind

    def test_exact_roster(self):
        for size in (3, 5, 10):
            peer, fixture, kind = self.fixture(size)
            tool = Mock()
            guard.disband(peer, fixture, None, 'test', tool, kind)
            tool.assert_called_once()
            self.assertEqual(tool.call_args.args[1], 'disband' if size == 10 else 'disband_arena')
            self.assertTrue(fixture['qa' + kind + 'DisbandVerified'])
            self.assertTrue(fixture['qaFounderCleanupReady'])

    @patch.object(guard.time, 'sleep')
    def test_pending_disband_commit_only_retries_the_read(self, sleep):
        peer, fixture, kind = self.fixture(5)
        snapshots = list(peer.sql.side_effect)
        snapshots.insert(3, [['7'], ['founder_read_complete']])
        peer.sql.side_effect = snapshots
        tool = Mock()
        guard.disband(peer, fixture, None, 'test', tool, kind)
        tool.assert_called_once()
        sleep.assert_called_once()
        self.assertTrue(fixture['qaArenaDisbandVerified'])

    @patch.object(guard.time, 'sleep')
    def test_reject_foreign_member_changed_registration_or_incomplete_read(self, _sleep):
        for size in (3, 5, 10):
            for fault in ('roster', 'account', 'empty', 'wrong-name', 'duplicate', 'stale-guild'):
                with self.subTest(size=size, fault=fault):
                    peer, fixture, kind = self.fixture(size)
                    snapshots = list(peer.sql.side_effect)
                    if fault == 'roster':
                        snapshots[2][1][1] = '800'
                    elif fault == 'account':
                        peer.owned_account.side_effect = lambda a: a['accountId'] + (a['guid'] == 11)
                    elif fault == 'empty':
                        snapshots[1] = []
                    elif fault == 'wrong-name':
                        snapshots[1][0][1] = 'Other'
                    elif fault == 'duplicate':
                        fixture['extras'][0]['accountId'] = fixture['secondary']['accountId']
                    elif fault == 'stale-guild':
                        snapshots[3:] = [[['7'], ['founder_read_complete']]] * 21
                    peer.sql.side_effect = snapshots
                    tool = Mock()
                    with self.assertRaises(RuntimeError):
                        guard.disband(peer, fixture, None, 'test', tool, kind)
                    if fault != 'stale-guild':
                        tool.assert_not_called()
                    self.assertNotIn('qaFounderCleanupReady', fixture)

    def test_incomplete_registration(self):
        for size in (3, 5, 10):
            peer, fixture, kind = self.fixture(size)
            snapshots = list(peer.sql.side_effect)
            del snapshots[2][-2]
            peer.sql.side_effect = snapshots
            tool = Mock()
            guard.disband(peer, fixture, None, 'test', tool, kind)
            tool.assert_called_once()
            self.assertEqual(len(fixture['qa' + kind + 'MemberGuids']), size - 1)

    def test_invalid_cohort_size_or_privileges(self):
        for faults in ({'peerLevel': 1}, {'qaExtraPeers': 3}, {'qaGm': True}, {'qaArenaFounders': True}, {'qaGuildId': 7}):
            scenario = dict(qaGuild=True, qaGuildFounders=True, qaPeer=True, qaGm=False, qaExtraPeers=8,
                            qaLevel=80, peerLevel=80)
            with self.assertRaises(RuntimeError):
                guard.validate_scenario({**scenario, **faults})


if __name__ == '__main__':
    unittest.main()
