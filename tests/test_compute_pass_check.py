"""Strict first-observation records for the four GPUFX compute stages."""
import unittest

from compute_pass_check import review


def rows(*messages):
    return "".join("[12:19:49.311] GPUFX COMPUTE12 " + row + "\n" for row in messages)


INIT = "mode=native shaders=14 shared=1"
CLEAR = "verified stage=0 epoch=1 bytes=5242880"
AIR = "verified stage=1 epoch=1 bytes=6029312"
STEP = "verified stage=2 epoch=1 bytes=6029392"
VIEW = "verified stage=3 epoch=1 bytes=6042264"
START = rows(INIT, CLEAR, AIR, STEP, VIEW)
NATIVE = "native stage=1 epoch=1 proofReads=4"
RUN = START + rows(NATIVE, "native stage=2 epoch=1 proofReads=4 joined=air",
                   "native stage=3 epoch=1 proofReads=4")


class ComputePassCheck(unittest.TestCase):
    def test_native_stages_first_uses_not_dispatches(self):
        r = review(RUN, "native")
        self.assertTrue(r["verified"], r)
        self.assertEqual(r["native_stages"], ["air", "advance", "view"])
        self.assertEqual(r["proof_only"], ["slots"])
        self.assertEqual(r["verifiedBytes"], 6042264)
        self.assertEqual(r["proofReads"], 4)
        self.assertEqual(r["publications"], 3)
        self.assertTrue(r["stages"]["advance"]["native"])
        self.assertFalse(r["stages"]["slots"]["native"])

    def test_preload_closes_the_current_stage_set_but_keeps_device_totals(self):
        a,b = "STREAMWORLD map NW_DANTI01: test\n", "STREAMWORLD map AF_PLACE_SHINJUKU: test\n"
        second = rows("verified stage=0 epoch=2 bytes=11285144","verified stage=1 epoch=2 bytes=12071576",
                      "native stage=1 epoch=2 proofReads=6")
        receipt = review(a+RUN+b+second,"native")
        self.assertTrue(receipt["verified"],receipt)
        self.assertEqual(receipt["verifiedBytes"],12071576)
        self.assertEqual(receipt["proofReads"],6)
        self.assertEqual(receipt["native_stages"],["air"])
        self.assertEqual(receipt["unobserved"],["advance","view"])
        self.assertEqual(receipt["scopes"][0]["native_stages"],["air","advance","view"])
        self.assertEqual(receipt["scopes"][1]["proof_only"],["slots"])
        self.assertTrue(review(a+RUN+b+RUN,"native")["verified"])
        for text in (a+RUN+b, a+b+RUN, RUN+a+second, a+RUN+a+second.replace("epoch=2","epoch=1"),
                     a+RUN+b+rows("native stage=0 epoch=1 proofReads=4"),
                     a+START+b+second, a+RUN+b+second.replace("proofReads=6","proofReads=4")):
            self.assertFalse(review(text,"native")["verified"],text)

    def test_partial_and_proof(self):
        s = rows(INIT, CLEAR, AIR, "native stage=1 epoch=1 proofReads=2")
        r = review(s, "native")
        self.assertTrue(r["verified"], r)
        self.assertEqual(r["unobserved"], ["advance", "view"])
        self.assertEqual(list(r["stages"]), ["slots", "air"])
        proof = START.replace("mode=native", "mode=proof")
        self.assertTrue(review(proof, "proof")["verified"])
        self.assertFalse(review(proof + rows(NATIVE), "proof")["verified"])
        self.assertFalse(review(START, "native")["verified"])
        self.assertFalse(review(RUN, "proof")["verified"])
        self.assertFalse(review(RUN, "bad")["verified"])

    def test_m60_mismatch_is_a_failure(self):
        sample = rows(INIT, CLEAR, "fallback=compute bytes hr=00000000 mismatches=1 first=4")
        r = review(sample, "native")
        self.assertFalse(r["verified"])
        self.assertEqual(r["fallback"], 1)
        self.assertEqual(r["fallbacks"][0]["first"], 4)
        self.assertEqual(r["mismatches"], 1)
        self.assertEqual(r["native_stages"], [])
        self.assertFalse(review(RUN+rows("fallback=compute device hr=80004005 mismatches=0 first=0"),
                                "native")["verified"])

    def test_bounded_physical_differences(self):
        row = ("bounded stage=1 epoch=1 n=1 changedWords=2 changedBytes=3 positionM=0 "
               "velocityMps=5.96e-08 temperatureK=9.53e-07 potential=0 divergence=0 "
               "massKg=8.47e-09 heatJ=0.00255 kineticJ=7.77e-08 biasMps=3.63789e-12 "
               "driftM=1.81895e-13 massRatio=1e-06 heatRatio=0.0001 kineticRatio=0.0001 "
               "worstRatio=0.015625 invalid=0 discrete=0")
        second = row.replace("n=1 ", "n=2 ").replace("changedWords=2", "changedWords=5").replace("changedBytes=3", "changedBytes=8")
        result = review(RUN+rows(row, second), "native")
        self.assertTrue(result["verified"], result)
        self.assertEqual(result["changedWords"], 5)
        self.assertEqual(result["changedBytes"], 8)
        self.assertEqual(result["worst"]["temperatureK"], 9.53e-7)
        self.assertFalse(review(rows(INIT, row)+RUN, "native")["verified"])
        self.assertFalse(review(RUN+rows(row, row), "native")["verified"])
        for a, b in (("positionM=0", "positionM=3"), ("invalid=0", "invalid=1"), ("discrete=0", "discrete=1"),
                     ("epoch=1", "epoch=2"), ("stage=1", "stage=2"), ("worstRatio=0.015625", "worstRatio=0"),
                     ("velocityMps=5.96e-08", "velocityMps=0.1"), ("massRatio=1e-06", "massRatio=1.2"),
                     ("kineticRatio=0.0001", "kineticRatio=inf"), ("heatRatio=0.0001", "heatRatio=1.3"),
                     ("driftM=1.81895e-13", "driftM=0.001"), ("changedWords=2", "changedWords=0")):
            self.assertFalse(review(RUN+rows(row.replace(a,b)), "native")["verified"], a)

    def test_region_diagnostics(self):
        event = ("diff stage=1 epoch=1 key=128 kernel=CsProject region=air bytes=524288 first=4 "
                 "offset=4 value11=3F800000 value12=3F800001 changedBytes=8 changedWords=7 nonfinite=0 "
                 "maxAbs=1.1920929e-07 maxAt=4 maxUnits=1 max11=3F800000 max12=3F800001")
        r = review(RUN+rows(event), "native")
        self.assertFalse(r["verified"])
        self.assertEqual(r["differences"][0]["region"], "air")
        self.assertEqual(r["differences"][0]["value12"], "3F800001")
        for old, new in (("3F800001", "3F800000"), ("changedBytes=8", "changedBytes=4"),
                         ("maxAbs=1.1920929e-07", "maxAbs=inf"), ("maxAt=4", "maxAt=5")):
            self.assertEqual(review(RUN+rows(event.replace(old, new)), "native")["differences"], [])

    def test_recovery_does_not_carry_approvals(self):
        restored = "restored epoch=2 domains=2 bytes=11809432"
        self.assertFalse(review(RUN+rows(restored, "native stage=1 epoch=2 proofReads=6"),
                                "native")["verified"])
        resumed = RUN+rows(restored, "verified stage=1 epoch=2 bytes=13382296",
                           "native stage=1 epoch=2 proofReads=7")
        r = review(resumed, "native")
        self.assertTrue(r["verified"], r)
        self.assertEqual(r["stages"]["air"]["proofs"], 2)
        self.assertEqual(r["verifiedBytes"], 13382296)
        self.assertEqual(len(review(RUN+RUN, "native")["devices"]), 2)
        self.assertFalse(review(RUN+rows(INIT, NATIVE), "native")["verified"])
        self.assertFalse(review(resumed.replace("proofReads=7", "proofReads=6"), "native")["verified"])
        self.assertFalse(review(resumed.replace("11809432", "11809424"), "native")["verified"])

    def test_invalid_lines_undo_a_success(self):
        for bad in ("", rows(INIT), rows(INIT, INIT, CLEAR, NATIVE), rows(NATIVE)+RUN,
                    RUN+rows(NATIVE), RUN+rows(AIR), RUN+rows("other=1"),
                    RUN+rows("fallback=invalid"), RUN+rows("native stage=0 epoch=2 proofReads=5"),
                    RUN+rows("native stage=0 epoch=1 proofReads=5 joined=slots")):
            self.assertFalse(review(bad, "native")["verified"], bad)

    def test_malformed_fields_and_values(self):
        for src, dst in (("shared=1", "shared=0"), ("shaders=14", "shaders=13"),
                         ("shaders=14", "shaders=14 shaders=14"), ("shaders=14", "shaders=14 extra=2"),
                         ("stage=3", "stage=4"), ("stage=2", "stage=-1"), ("stage=2", "stage=02"),
                         ("epoch=1", "epoch=0"), ("epoch=1", "epoch=3"), ("proofReads=4", "proofReads=3"),
                         ("proofReads=4", "proofReads=4294967296"), ("bytes=6029392", "bytes=6029391"),
                         ("bytes=6029392", "bytes=18446744073709551616"), ("joined=air", "joined=view")):
            self.assertFalse(review(RUN.replace(src, dst), "native")["verified"], f"{src} to {dst}")


if __name__ == "__main__":
    unittest.main()
