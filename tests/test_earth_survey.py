"""One-region requests and local publication, no network or game required."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import earth_survey as survey

A,B=48.5217,9.0551


def sample():
    return json.dumps(dict(elements=[dict(type="way",id=1,tags={"highway":"residential"},
                                          geometry=[dict(lat=A,lon=B),dict(lat=A+.01,lon=B)])])).encode()


class LocalTown(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)

    def test_opt_in_before_request(self):
        with patch.object(survey,"request",side_effect=AssertionError):
            with self.assertRaises(FileNotFoundError):
                survey.fetch(self.root,A,B)
            for a,b in [(90,0),(0,181),(float("nan"),0),(1,float("inf"))]:
                with self.assertRaises(ValueError):
                    survey.fetch(self.root,a,b,online=True)
            with self.assertRaises(ValueError):
                survey.fetch(self.root,A,B,online=1)
        self.assertFalse(list(self.root.iterdir()))

    def test_local_reuse_and_integrity(self):
        with patch.object(survey,"request",return_value=sample()) as query,patch.object(survey.time,"sleep") as wait:
            target,receipt=survey.fetch(self.root,A,B,online=True)
            self.assertEqual(query.call_count,3)
            self.assertEqual(wait.call_count,2)
            self.assertEqual(receipt["downloaded_bytes"],3*len(sample()))
            self.assertTrue(all(x.args[0].endswith('out geom;') for x in query.call_args_list))
        with patch.object(survey,"request",side_effect=AssertionError):
            self.assertEqual(survey.fetch(self.root,A,B)[1]["requests"],0)
            self.assertEqual(survey.fetch(self.root,A,B,online=True)[1]["requests"],0)
            with self.assertRaises(FileNotFoundError):
                survey.fetch(self.root,A+.1,B)
            path=target/"water.json"
            path.write_bytes(path.read_bytes()+b' ')
            with self.assertRaises(ValueError):
                survey.fetch(self.root,A,B,online=True)

    def test_error_responses_never_become_maps(self):
        for bad in (b'<!doctype html>',b'{"remark":"timeout","elements":[]}',b'{"elements":[{"id":2,"type":"way"}]}'):
            with patch.object(survey,'request',return_value=bad),self.assertRaises(ValueError):
                survey.fetch(self.root,A,B,online=True)
            self.assertFalse(list(self.root.rglob("*.json")))

    def test_no_named_survey_input_or_external_credential(self):
        for query in survey.queries(A,B).values():
            self.assertNotIn("http",query)
            self.assertNotIn("user:",query)
            self.assertIn("[timeout:50]",query)
            self.assertIn("[maxsize:134217728]",query)
        with self.assertRaises(ValueError):
            survey.build(self.root,self.root,A,B,game=self.root,online=True)


if __name__=="__main__":
    unittest.main()
