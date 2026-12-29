"""EDF4.1 soldiers play EDF4.1's talk and script gestures, on EDF4.1's skeleton (docs/notes/edf41-reference-comparison.md).

EDF6's own soldier files name EDF6's gestures (npc_ap029_merge when a squad joins), whose body bones are bound 90..150 degrees
from 4.1's bones of the same names: a 4.1 soldier playing one folds up. tools/make_edf41_objects.py soldier_gestures gives
each 4.1 soldier 4.1's appeal_animation, its CANMs and a copy of EDF6's talk file naming 4.1's gestures.
"""
from __future__ import annotations

import unittest
from unittest import mock

import cas_legacy
import dsgo
import edf41_friend_checks as checks
import edf41_objects as eo
import make_edf41_objects as convert
import sgo

TARGET = 'OBJECT/EDF41/AIARMYSOLDIER_AF.SGO'


def mutated(rel: str, data: bytes):
    """eo.read with `rel`'s bytes replaced."""
    read = eo.read
    return mock.patch.object(eo, 'read', side_effect=lambda r, *a: data if r == rel else read(r, *a))


class NpcGestures(unittest.TestCase):
    def test_shipped(self):
        checks.edf41_friend_gestures_shipped()

    def test_edf6_gesture_folder_is_rejected(self):
        doc = dsgo.parse(eo.read(TARGET))
        doc.root.get('appeal_animation').items[1] = 'APP:/OBJECT/EDF6ARMYSOLDIER/APPEAL/'
        with mutated(TARGET, dsgo.write(doc)), self.assertRaises(AssertionError):
            checks.edf41_friend_gestures_shipped()

    def test_edf6_talk_gesture_is_rejected(self):
        rel = convert.rel_of(sgo.load(data=eo.read(TARGET))['game_object_talk_setting'][0])
        doc = dsgo.parse(eo.read(rel))
        entry = doc.root.get('合流').items[convert.TALK_ENTRIES].items[0]
        entry.items[convert.TALK_GESTURE] = 'npc_ap029_merge'
        with mutated(rel, dsgo.write(doc)), self.assertRaises(AssertionError):
            checks.edf41_friend_gestures_shipped()

    def test_gesture_on_another_skeleton_is_rejected(self):
        rel = 'OBJECT/ARMYSOLDIER/APPEAL/AP002.CANM'
        data = eo.read(rel)
        with mutated(rel, data.replace('koshi'.encode('utf-16le'), 'kosho'.encode('utf-16le'))), self.assertRaises(AssertionError):
            checks.edf41_friend_gestures_shipped()

    def test_talk_takes_the_4_1_line_in_turn(self):
        six = eo.read(convert.rel_of(sgo.load(data=eo.read(TARGET))['game_object_talk_setting'][0]))
        out = sgo.load(data=convert.talk_with_gestures(six, {'合流': [1, 0, 0, 0, [['a', 'ap900', 0], ['b', 'ap901', 0]]]}))
        named = [e[convert.TALK_GESTURE] for e in convert.talk_entries(out['合流'])]
        self.assertEqual(named, [('ap900', 'ap901')[i % 2] for i in range(len(named))])
        self.assertGreater(len(named), 2)
        self.assertEqual({e[convert.TALK_GESTURE] for k, v in out.items() if k != '合流' for e in convert.talk_entries(v)}, {''})
        before = sgo.load(data=six)
        for doc in (before, out):
            for row in doc.values():
                for e in convert.talk_entries(row):
                    e[convert.TALK_GESTURE] = ''
        self.assertEqual(before, out)      # nothing but the gestures

    def test_canm_version_is_checked(self):
        with self.assertRaises(Exception):
            cas_legacy.canm_from_legacy(eo.read('OBJECT/ARMYSOLDIER/APPEAL/AP002.CANM'))   # already EDF6's 0x300


if __name__ == '__main__':
    unittest.main()
