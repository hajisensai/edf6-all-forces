"""Offline RMPA translation, vertex-level overlap and strict receipt tests."""
from __future__ import annotations

import copy
from pathlib import Path
import struct
import unittest
from unittest.mock import patch

import numpy as np
import earth_local_spawn as spawn
import rmpa


def points(names=('alpha','second','camera')):
    data=bytearray(64+48*len(names))
    struct.pack_into('>II',data,32,1,64)
    data.extend('Cylinder\0'.encode('utf-16-be'))
    for i,name in enumerate(names):
        pos=64+48*i
        struct.pack_into('>I',data,pos,i)
        struct.pack_into('>3f',data,pos+4,-244.+i,.8,139.)
        struct.pack_into('>3f',data,pos+20,-177.+i,2.4,182.)
        struct.pack_into('>II',data,pos+36,len(name),len(data)-pos)
        data.extend((name+'\0').encode('utf-16-be'))
    return bytes(data)


AC=(b'CreateVehicle2("alpha", "app:/object/one.sgo", 1.00);\r\n'
    b'CreateFriend("second", "app:/object/two.sgo", 1.00, false);\r\n')


def receipt(data,script=AC):
    entries=spawn.bindings(data,script)
    numbers=[dict(slot=i,model=m,pieces=3,intersecting=1,building_rows=[3],after=0,clearance_hits=0,
                  heading_error_rad=0.,height_change=0.) for i,_,_,m,_,_,_ in entries]
    return dict(version=spawn.VERSION,vehicles=len(entries),checks=numbers,original=spawn.sha(data),
                mission=spawn.sha(script),profile={'id':'region'},moves=[dict(slot=1,name='alpha',
                model='one.sgo',offset=64,dx=-9,dz=3)])


class Receipt(unittest.TestCase):
    def test_only_translation_fields_and_exact_facing(self):
        data=points()
        audit=receipt(data)
        moved=spawn._translate(data,AC,audit)
        for i,(x,y) in enumerate(zip(data,moved)):
            if x!=y:
                self.assertIn(i-64,{a+k for a in (4,12,20,28) for k in range(4)})
        old,new=rmpa.points(data),rmpa.points(moved)
        self.assertEqual(old[1:],new[1:])
        self.assertEqual(new[0].pos,(-253.,old[0].pos[1],142.))
        self.assertEqual(new[0].face,(-186.,old[0].face[1],185.))
        np.testing.assert_array_equal(spawn.frame(old[0]),spawn.frame(new[0]))
        audit['active']=spawn.sha(moved)
        with patch.object(spawn,'layer',return_value=(None,None,audit['profile'])):
            self.assertEqual(spawn.apply(data,audit,mission=AC,folder=Path('.'),dem=Path('grid')),moved)
            with patch.object(spawn,'prepare',return_value={'different':True}):
                with self.assertRaisesRegex(ValueError,'geometry changed'):
                    spawn.apply(data,audit,mission=AC,folder=Path('.'),dem=Path('grid'),mods=Path('.'))

    def test_changed_input_stale_ordinal_and_false_positive_are_refused(self):
        data=points()
        audit=receipt(data)
        with self.assertRaises(ValueError):
            spawn._translate(data+b'x',AC,audit)
        with self.assertRaises(ValueError):
            spawn._translate(data,AC+b' ',audit)
        for field,value in [('dx',0.125),('dx',26),('dx',True),('offset',68),('name','camera'),('slot',2),
                            ('model','other.sgo')]:
            edited=copy.deepcopy(audit)
            edited['moves'][0][field]=value
            with self.assertRaises(ValueError,msg=field):
                spawn._translate(data,AC,edited)
        for field,value in [('intersecting',0),('pieces',0),('building_rows',[]),('unsupported','not readable'),
                            ('after',1),('clearance_hits',1),('height_change',1),('heading_error_rad',1.e-9)]:
            edited=copy.deepcopy(audit)
            edited['checks'][0][field]=value
            with self.assertRaises(ValueError,msg=field):
                spawn._translate(data,AC,edited)
        with self.assertRaises(ValueError):
            spawn._translate(data,AC,dict(audit,moves=audit['moves']*2))

    def test_actor_shared_by_other_script_or_ambiguous_point_is_untouched(self):
        for data,ac in ((points(),AC+b'Camera("alpha");\n'),(points(('alpha','second','alpha')),AC)):
            proof=receipt(data,ac)
            with self.assertRaises(ValueError):
                spawn._translate(data,ac,proof)
            self.assertEqual(spawn._translate(data,ac,dict(proof,moves=[])),data)

    def test_grid_and_heights_are_part_of_the_binding(self):
        data=points()
        proof=receipt(data)
        proof['active']=spawn.sha(spawn._translate(data,AC,proof))
        with patch.object(spawn,'layer',return_value=(None,None,{'id':'different'})):
            with self.assertRaisesRegex(ValueError,'catalogue changed'):
                spawn.apply(data,proof,mission=AC,folder=Path('.'),dem=Path('grid'))
        with self.assertRaises(ValueError):
            spawn.apply(data,dict(proof,active='wrong'),mission=AC,folder=Path('.'),dem=Path('grid'))

    def test_only_explicit_parked_equal_endpoints_get_the_native_zero_branch(self):
        data=bytearray(points())
        struct.pack_into('>3f',data,68,0.,.8,0.)
        struct.pack_into('>3f',data,84,0.,.8,0.)
        data=bytes(data)
        ac=AC.replace(b'one.sgo',b'one_parked_mission.sgo')
        proof=receipt(data,ac)
        proof['parked']=True
        proof['moves'][0].update(model='one_parked_mission.sgo',dx=-93,dz=-146)
        proof['checks'][0].update(zero=True,flight=True,ground_gap_m=.12299)
        q=rmpa.points(spawn._translate(data,ac,proof))[0]
        self.assertEqual(q.pos,q.face)
        self.assertEqual(q.pos,(-93.,rmpa.points(data)[0].pos[1],-146.))
        np.testing.assert_array_equal(spawn.frame(q,zero=True),np.eye(3))
        for key,value in [('ground_gap_m',-.04),('ground_gap_m',1.4),('legacy',True),('flight',False)]:
            bad=copy.deepcopy(proof)
            bad['checks'][0][key]=value
            with self.assertRaises(ValueError):
                spawn._translate(data,ac,bad)
        with self.assertRaises(ValueError):
            spawn._translate(data,ac,dict(proof,parked=False))
        with self.assertRaises(ValueError):
            spawn.shifted(q,300,0,zero=True)

    def test_unspecified_heading_and_roundoff_are_rejected(self):
        p=rmpa.Point('a',(1.,.8,3.),(1.,.9,3.))
        with self.assertRaises(ValueError):
            spawn.frame(p)
        p=rmpa.Point('a',(0.0000001,.8,3.),(1.,.9,3.))
        with self.assertRaises(ValueError):
            spawn.shifted(p,12,0)


class Contact(unittest.TestCase):
    def setUp(self):
        # Two triangles, one vertical square; an axis-aligned cube.
        self.wall=np.array([[[0.,0.,-2.],[0.,4.,-2.],[0.,4.,2.]],[[0.,0.,-2.],[0.,4.,2.],[0.,0.,2.]]])
        self.town=spawn.Town(None,[])
        self.town.low=np.array([self.wall.min((0,1))])
        self.town.high=np.array([self.wall.max((0,1))])
        self.town.surfaces[0]=self.wall,self.wall.min(1),self.wall.max(1)
        self.point=rmpa.Point('a',(0.,0.,0.),(0.,0.,1.))
        points=np.array([[x,y,z] for x in (-1.,1.) for y in (0.,1.) for z in (-1.,1.)])
        self.vehicle=spawn.vehicle([(points,.1)],self.point)

    def test_contact_uses_convex_skin_and_height(self):
        self.assertTrue(self.town.hits(self.vehicle,np.array([1.04,.8,0.])))
        self.assertFalse(self.town.hits(self.vehicle,np.array([1.12,.8,0.])))
        self.assertTrue(self.town.hits(self.vehicle,np.array([1.12,.8,0.]),clearance=.3))
        self.assertFalse(self.town.hits(self.vehicle,np.array([0.,5.,0.])))
        self.assertFalse(self.town.hits(self.vehicle,np.array([0.,.8,4.])))

    def test_support_checks_intersections_of_folded_ground_edges(self):
        # One terrain triangle diagonal intersects a box edge at (2,2).
        # Counting box corners only would miss the highest point.
        class Terrain:
            @staticmethod
            def bed(e,n):
                return 2.-np.abs(4.+e-n)
        box=([],np.array([[1.,2.5,2.]]),np.array([[2.5,3.,2.5]]),[])
        self.assertAlmostEqual(spawn._surface_gap(Terrain(),box,np.zeros(3)),.5)

    def test_player_clearance_uses_mission_positions(self):
        self.town.height=lambda p,x,z:p.pos[1]+5.
        boxes=spawn._players(points(),b'CreatePlayer("second");',self.town)
        self.assertEqual(len(boxes),1)
        self.assertLess(boxes[0][0][0],-243.)
        self.assertGreater(boxes[0][1][2],139.)
        with self.assertRaises(ValueError):
            spawn._players(points(),b'CreatePlayer("missing");',self.town)

    def test_nearest_collision_free_lattice_and_occupied_neighbour(self):
        self.town.height=lambda p,x,z:0.
        self.town.blocked=lambda x,z:False
        self.assertEqual(spawn.locations(self.point,[],self.vehicle,self.town),(-2,0))
        avoid=[(np.array([-4.,0.,-1.]),np.array([-1.,2.,1.]))]
        self.assertEqual(spawn.locations(self.point,avoid,self.vehicle,self.town),(2,0))
        self.town.blocked=lambda x,z:True
        self.assertIsNone(spawn.locations(self.point,[],self.vehicle,self.town))


if __name__=='__main__':
    unittest.main()
