"""Synthetic edit tests. No game data required."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import campaign_rework as cr
import campaign_overlay as overlay
import campaign_levels as levels


class CampaignTests(unittest.TestCase):
    def test_script(self):
        script = '''void Main() {
            WaitPreload();
            CreatePlayer("p");
            // CreateEnemyGroup("unused",2,"app:/object/bug.sgo",99,1,true);
            unit = CreateFriendSquad("a", 4, "app:/object/AiArmySoldier_AF_Leader.sgo",
                "app:/object/member.sgo", 4, 0.9, true).SetAiRoute("r");
            CreateEnemyGroup_Area("nest","app:/object/bug.sgo", 10, 1.5, false);
            e.Factor_AllEnemyDestroy(4);
            MissionClear();
        }'''
        result, stats = cr.remake('EDF6/M001', script, {'p':[0,0], 'a':[30,0]}, 1)
        self.assertEqual(stats['converted'], 1)
        self.assertGreater(stats['ally_delta'], 0)
        self.assertGreater(stats['enemy_delta'], 0)
        self.assertIn('3, 0.9, true).SetAiRoute("r")', result)
        self.assertIn('CreateFriendSquad("a", 12.0f', result)
        self.assertIn('99,1,true', result)
        self.assertIn('1.5, false);', result)
        self.assertEqual(script.split('e.Factor_')[1], result.split('e.Factor_')[1])
        with self.assertRaises(ValueError):
            cr.remake('EDF6/M001', result, {}, 1)

    def test_group_handles(self):
        script = '''WaitPreload(); CreatePlayer("p"); AddGroupObjectBegin();
            boss=CreateEnemy("b","app:/object/boss.sgo",1,false);
            tracked=AddGroupObjectEnd();'''
        result, _ = cr.remake('EDF6/M001', script, {'p':[0,0], 'b':[2,3]}, 0)
        self.assertLess(result.index('AddGroupObjectEnd'),result.index('CreateEnemyGroup'))
        self.assertEqual(result.count('boss.sgo'),1)

    def test_event_wait(self):
        src = '''void Main_usercode() {
          e = internal_CreateEvent("__0001_game_event","foo");
          e.Factor_Wait(20);
          e.Factor_TeamObjectCount(TEAM_ID_ENEMY, 5);
        }
        void __0001_game_event_usercode() {}'''
        _, times, _ = cr.phases(src)
        self.assertEqual(times['__0001_game_event_usercode'],(20,6))

    def test_story_string_does_not_absorb_later_calls(self):
        src = 'internal_CreateEvent("cue","(a,b）"); CreateEnemy("p", "bug", 1); MissionClear();'
        calls = list(cr.story_calls(src))
        self.assertEqual(calls,[('internal_CreateEvent',('"cue"','"(a,b）"')),('MissionClear',())])
        self.assertEqual(calls,list(cr.story_calls(src.replace('bug','ant'))))

    def test_wrapper_binds_each_site(self):
        src = 'void HiveSetUp(Object object, int count){ object.SetEnemyGenerator(0, "b.sgo", count); }'
        expanded = cr.inline_spawns(src+' HiveSetUp(a, 2); HiveSetUp(b, 4);')
        self.assertIn('a.SetEnemyGenerator(0, "b.sgo", 2)',expanded)
        self.assertIn('b.SetEnemyGenerator(0, "b.sgo", 4)',expanded)
        self.assertEqual(expanded.count('SetEnemyGenerator'),2)

    def test_reserve_tuning_preserves_story(self):
        script = 'WaitPreload(); CreatePlayer("p"); CreateEnemy("a","app:/object/bug.sgo",1,false); MissionClear();'
        points = {'p':[0,0],'a':[100,20]}
        for action,extra in [('reinforce',4),('relief',12)]:
            base, info = cr.remake('test',script,points,0)
            tuned, changes = cr.remake('test',script,points,0,action)
            self.assertEqual(changes['ally_delta']-info['ally_delta'],extra)
            self.assertEqual(list(cr.story_calls(base)), list(cr.story_calls(tuned)))

    def test_level_rules_preserve_story_and_count(self):
        src = ('CreateFriendSquad("p", 12.0f, "a.sgo", "b.sgo", 3, 1.0f, false);\n'
               'a = CreateEnemyGroup("q", 20, "bug.sgo", 17, lv * 0.5f, true).SetAiRoute("r");\n'
               'obj.SetEnemyGenerator(0,"bug.sgo",7,2,0.5,40,false); MissionClear();')
        out = levels.apply(src, {'net5/easy':[.8,2],'solo/hard':1.5},cr)
        self.assertEqual(list(cr.story_calls(src)),list(cr.story_calls(out)))
        self.assertIn('PlayerCount() == 5',out)
        self.assertIn('!IsOnlineMode()',out)
        self.assertIn('17,( lv * 0.5f) * AFEnemyLevel()',out)
        self.assertIn('7,(2) * AFEnemyLevel(),0.5,40',out)
        self.assertEqual(out.count('CreateFriendSquad('),3)
        self.assertEqual(out.count('CreateEnemyGroup('),1)
        with self.assertRaises(ValueError):
            levels.apply(out,{'solo/hard':1.5},cr)
        with self.assertRaises(ValueError):
            levels.functions({'net9/hard':1.5})

    def test_matrix_reserves_match_script(self):
        scene = dict(adjust=[-1,-1,0,1],placements=[
            dict(name=str(i),squad=str(i//2),level=2.) for i in range(4)])
        levels.adjust(scene,[.8,2])
        self.assertEqual([p['level'] for p in scene['placements']],[2.5]*6+[2.,1.6])
        self.assertEqual(len(set(p['name'] for p in scene['placements'])),8)

    def test_all_shipped_branches_are_renderable(self):
        src = ('WaitPreload(); CreatePlayer("p"); '
               'CreateFriendSquad("p",12.0f,"l.sgo","m.sgo",3,1.0f,false); '
               'CreateEnemyGroup("q",20,"u.sgo",10,1,false); MissionClear();')
        for key,rules in levels.LEVELS.items():
            with self.subTest(key=key):
                self.assertNotIn(key,cr.PROTECTED)
                out=levels.apply(src,rules,cr,{'p':[0,0],'q':[320,0]})
                self.assertEqual(list(cr.story_calls(src)),list(cr.story_calls(out)))
                self.assertEqual(out.count('{'),out.count('}'))
                self.assertEqual(out.count('('),out.count(')'))
                self.assertEqual(out.count(levels.BEGIN),1)

    def test_transport_is_not_an_enemy(self):
        from types import SimpleNamespace
        src='CreatePlayer("start"); CreateTransporter("drop","land","plane.sgo","","cargo.sgo",1);'
        args=SimpleNamespace(armor=100,dps=10,range=60,spread=.5,policy='sweep',difficulty='hard')
        scene,report=cr.scenario('sample',src,({'start':[0,0],'drop':[40,0]}, {}, {}, {}),0,None,{},args)
        self.assertEqual(scene['placements'],[])
        self.assertEqual(report['issues']['player_transport_not_piloted'],1)

    def test_upgrade_checks_previous_and_rolls_back(self):
        from unittest.mock import patch
        import json
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)/'profile'
            old,new=Path(tmp)/'old',Path(tmp)/'new'
            for build in [old,new]:
                entries={}
                for key in ['EDF6/M001','EDF6/M002']:
                    dest=build/'Mods/MISSION'/key/'MISSION.AC'
                    dest.parent.mkdir(parents=True)
                    data=(cr.MARK+'\n'+build.name).encode()
                    dest.write_bytes(data)
                    entries[key]=dict(sha256=hashlib.sha256(data).hexdigest())
                (build/'report.json').write_text(json.dumps(dict(missions=entries)))
                if build==old:
                    original=entries
                    overlay.deploy(root,old/'Mods',entries,'install')
            original_replace=overlay.os.replace
            def fail_second(src,dst):
                if dst.parent.name=='M002':
                    raise OSError('blocked')
                original_replace(src,dst)
            with patch.object(overlay.os,'replace',side_effect=fail_second):
                with self.assertRaises(OSError):
                    overlay.upgrade(root,new,old)
            overlay.deploy(root,old/'Mods',original,'verify')
            self.assertEqual(overlay.upgrade(root,new,old),2)
            with self.assertRaises(FileExistsError):
                overlay.upgrade(root,new,old)

    def test_overlay(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, root = Path(tmp)/'src', Path(tmp)/'profile'
            data = (cr.MARK+'\n').encode()
            entries = {}
            for k in ['EDF6/M001','EDF6_DLC/M201']:
                rel = Path('MISSION')/k/'MISSION.AC'
                (src/rel).parent.mkdir(parents=True)
                (src/rel).write_bytes(data)
                entries[k] = dict(sha256=hashlib.sha256(data).hexdigest())
            for action in ('install','install','verify'):
                self.assertEqual(overlay.deploy(root,src,entries,action),2)
            (root/rel).write_bytes(b'custom')
            for action in ('install','remove'):
                with self.assertRaises(FileExistsError):
                    overlay.deploy(root,src,entries,action)
            self.assertEqual((root/rel).read_bytes(),b'custom')
            (root/rel).write_bytes(data)
            overlay.deploy(root,src,entries,'remove')
            self.assertFalse(list(root.rglob('MISSION.AC')))


if __name__ == '__main__':
    unittest.main()
