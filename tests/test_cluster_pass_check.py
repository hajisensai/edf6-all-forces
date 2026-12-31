"""Cluster masks need both a private empty-list control and actual publications."""
import unittest

from cluster_pass_check import review


INSTALL = "installed=1 verified=1 capture=1 offlineOnly=1"


def proof(seq, lights, generation=3, changed=None):
    kind = "populated" if lights else "empty"
    changed = changed or ("180/430/55" if lights else "0/0/0")
    return (f"proof generation={generation} n={seq} lights={lights} host={lights} native={lights} groups=1x128x1 "
            f"inputs=231920 inputDifferent=0 returnedDifferent=0 compared=99840 changed={changed} "
            "different=0 first=0/00000000/00000000 approved=1 status=proof hr=00000000 "
            f"kind={kind} flagErrors=0 maskErrors=0")


def control(seq, generation=3):
    return (f"control generation={generation} n={seq} kind=empty executed=1 reference=1 host=0 native=0 "
            "inputs=231920 inputDifferent=0 seedErrors=0 returnedDifferent=0 compared=99840 changed=512/512/512 "
            "different=0 flagErrors=0 maskErrors=0 approved=1")


def publish(seq, count, frame, native, generation=3):
    kind = "populated" if count else "empty"
    return (f"publish generation={generation} n={seq} kind={kind} count={count} frame={frame} native={native} "
            "outputs=3 bytes=99840 executed=1 original=0 control=0")


def summary(frame, empty, populated, last, total=0, proofs=(1, 0), status="active", generation=3):
    n, checks = empty + populated, sum(proofs)
    return (f"generation={generation} frames={frame} native={n} proof={checks} fallback=0 approved={checks} "
            f"count={last} lights={total} empty={empty} reused={max(0, n - 3)} copies=13/8 status={status} "
            f"hr=00000000 calls={1416+frame} skipped=1416 populated={populated} "
            f"emptyProof={proofs[0]} populatedProof={proofs[1]} controls={proofs[0]}")


def log(*rows):
    return "".join("[12:55:55.316] CLUSTER12 " + line + "\n" for line in rows)


EMPTY = [INSTALL, proof(1, 0), control(1), summary(1, 0, 0, 0, status="proof"),
         publish(1, 0, 2, 1), summary(2, 1, 0, 0)]
BOTH = EMPTY + [proof(2, 1), summary(409, 407, 0, 1, proofs=(1, 1), status="proof"),
                publish(2, 2, 410, 408), summary(410, 407, 1, 2, 2, (1, 1)),
                summary(1800, 1496, 302, 0, 441, (1, 1))]


class ClusterCheck(unittest.TestCase):
    def test_success(self):
        result = review("noise\n" + log(*BOTH))
        self.assertTrue(result["verified"], result)
        self.assertTrue(result["complete"])
        self.assertEqual(result["native_profiles"], ["empty", "populated"])
        self.assertEqual(result["unobserved"], [])
        self.assertEqual((result["empty"], result["populated"], result["native"]), (1496, 302, 1798))
        self.assertEqual(result["calls"] - result["skipped"], 1800)
        self.assertEqual(len(result["proofs"]), 2)
        self.assertEqual(len(result["controls"]), 1)
        self.assertEqual(len(result["publications"]), 2)
        self.assertEqual(result["lights"], 441)
        self.assertTrue(review(log(*BOTH).replace("changed=0/0/0", "changed=512/48/7"))["verified"])

    def test_generation_reset_uses_only_its_own_install_and_proof(self):
        first = log(*BOTH)
        empty = log(*EMPTY[1:]).replace("generation=3","generation=6")
        result = review(first+"STREAMWORLD map B: current\n"+empty)
        self.assertFalse(result["verified"])  # previous work outside an explicit map
        text = "STREAMWORLD map A: first\n"+first+"STREAMWORLD map B: next\n"+empty
        result = review(text)
        self.assertTrue(result["verified"], result)
        self.assertFalse(result["complete"])
        self.assertEqual([s["native"] for s in result["scopes"]], [1798,1])
        self.assertEqual(result["unobserved"], ["populated"])
        self.assertEqual(result["scopes"][0]["native_profiles"], ["empty","populated"])
        self.assertEqual(result["scopes"][1]["native_profiles"], ["empty"])
        for invalid in ("", empty.replace("generation=6","generation=3"),
                        empty.replace("generation=6","generation=2"),
                        empty.replace("kind=empty","kind=populated"),
                        empty.replace("n=1 ", "n=3 "),
                        "\n".join(empty.splitlines()[3:]), "\n".join(empty.splitlines()[:3]),
                        empty.replace("native=1 outputs=", "native=2 outputs=")):
            malformed = review(text.replace(empty,invalid))
            self.assertFalse(malformed["verified"],invalid)
            self.assertFalse(malformed["complete"])
        self.assertFalse(review(text.replace("changed=512/512/512","changed=0/0/0",1))["verified"])

    def test_populated_first(self):
        rows = [INSTALL, proof(1, 2048), summary(1, 0, 0, 2048, proofs=(0, 1), status="proof"),
                publish(1, 2048, 2, 1), summary(2, 0, 1, 2048, 2048, (0, 1)),
                proof(2, 0), control(2), summary(3, 0, 1, 0, 2048, (1, 1), "proof"),
                publish(2, 0, 4, 2), summary(4, 1, 1, 0, 2048, (1, 1))]
        self.assertTrue(review(log(*rows))["verified"])
        self.assertFalse(review(log(*rows[:4]))["verified"])

    def test_every_stage_required(self):
        self.assertFalse(review("")["verified"])
        for skip in range(len(BOTH)-1):
            with self.subTest(skip=skip):
                self.assertFalse(review(log(*(BOTH[:skip] + BOTH[skip+1:])))["verified"])
        for n in (1, 2, 3, 4, 5, 7, 9):
            self.assertFalse(review(log(*BOTH[:n]))["verified"])

    def test_empty_and_populated_stand_alone_without_granting_other_profile(self):
        result = review(log(*EMPTY))
        self.assertTrue(result["verified"], result)
        self.assertFalse(result["complete"])
        self.assertEqual(result["unobserved"], ["populated"])
        self.assertEqual(result["native_profiles"], ["empty"])
        self.assertFalse(result["profiles"]["populated"]["published"])
        self.assertEqual(result["profiles"]["populated"]["native"], 0)
        self.assertEqual(result["profiles"]["empty"]["controls"], 1)
        populated = [INSTALL, proof(1, 33), summary(1, 0, 0, 33, proofs=(0, 1), status="proof"),
                     publish(1, 33, 2, 1), summary(2, 0, 1, 33, 33, (0, 1))]
        result = review(log(*populated))
        self.assertTrue(result["verified"], result)
        self.assertFalse(result["complete"])
        self.assertEqual(result["unobserved"], ["empty"])
        self.assertEqual(result["profiles"]["empty"]["state"], "unobserved")
        self.assertEqual(result["profiles"]["populated"]["controls"], 0)

    def test_proof_alone_is_not_a_publication(self):
        result = review(log(*BOTH[:8]))
        self.assertTrue(result["verified"], result)
        self.assertFalse(result["complete"])
        self.assertEqual(result["proof_only"], ["populated"])
        self.assertEqual(result["profiles"]["populated"]["state"], "proof_only")
        self.assertFalse(result["profiles"]["populated"]["verified"])
        self.assertEqual(result["native_profiles"], ["empty"])
        result = review(log(*EMPTY[:4]))
        self.assertFalse(result["verified"])
        self.assertEqual(result["proof_only"], ["empty"])
        self.assertEqual(result["native_profiles"], [])

    def test_private_and_real_evidence_cannot_substitute(self):
        for index, field, altered in [
            (0, "offlineOnly=1", "offlineOnly=0"), (1, "host=0", "host=1"),
            (1, "compared=99840", "compared=99839"), (1, "inputs=231920", "inputs=131072"),
            (1, "returnedDifferent=0", "returnedDifferent=1"), (1, "maskErrors=0", "maskErrors=1"),
            (2, "changed=512/512/512", "changed=512/512/511"), (2, "flagErrors=0", "flagErrors=1"),
            (2, "executed=1", "executed=0"), (2, "reference=1", "reference=0"),
            (2, "seedErrors=0", "seedErrors=1"), (2, "maskErrors=0", "maskErrors=1"),
            (2, "n=1 kind", "n=2 kind"), (2, "kind=empty", "kind=populated"),
            (2, "native=0", "native=1"), (2, "generation=3", "generation=4"),
            (4, "outputs=3", "outputs=2"), (4, "original=0", "original=1"),
            (4, "control=0", "control=1"), (4, "bytes=99840", "bytes=0"),
            (6, "changed=180/430/55", "changed=0/0/0"), (6, "native=1", "native=2"),
            (6, "lights=1", "lights=2049"), (6, "different=0", "different=1"),
            (6, "groups=1x128x1", "groups=1x127x1"), (6, "approved=1", "approved=0"),
            (6, "changed=180/430/55", "changed=1025/0/0"), (8, "n=2 kind", "n=1 kind"),
            (8, "generation=3", "generation=4"), (8, "executed=1", "executed=0")
        ]:
            with self.subTest(index=index, altered=altered):
                rows = BOTH.copy()
                self.assertIn(field, rows[index])
                rows[index] = rows[index].replace(field, altered, 1)
                self.assertFalse(review(log(*rows))["verified"])

    def test_bad_counters_and_malformed_rows(self):
        for before, after in [
            ("native=1798", "native=1799"), ("reused=1795", "reused=1800"),
            ("lights=441", "lights=2"), ("lights=441", "lights=999999"),
            ("populated=302", "populated=303"), ("empty=1496", "empty=1497"),
            ("fallback=0", "fallback=1"), ("approved=2", "approved=1"),
            ("hr=00000000", "hr=80004005"), ("count=0", "count=2049"),
            ("calls=3216", "calls=3215"), ("controls=1", "controls=0"),
            ("copies=13/8", "copies=13/7"), ("generation=3", "generation=2"),
            ("status=active", "status=proof"), ("emptyProof=1", "emptyProof=01"),
            ("emptyProof=1", "emptyProof=18446744073709551616")
        ]:
            with self.subTest(after=after):
                line = BOTH[-1].replace(before, after)
                self.assertNotEqual(line, BOTH[-1])
                self.assertFalse(review(log(*BOTH[:-1], line))["verified"])
        for extra in [INSTALL, BOTH[2], BOTH[-1], BOTH[8], "control", "publish", "unknown=yes",
                      BOTH[-1]+" reused=1795", BOTH[-1]+" invalid=2",
                      summary(5400, 5096, 302, 0, 441, (1, 1))]:
            self.assertFalse(review(log(*BOTH, extra))["verified"])


if __name__ == "__main__":
    unittest.main()
