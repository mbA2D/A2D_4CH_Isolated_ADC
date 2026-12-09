import sys
from pathlib import Path
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from adc_skew_test import spread_bounds,align_intervals

class SkewAnalysisTests(unittest.TestCase):
    def test_overlap_is_not_evidence_of_nonzero_skew(self):
        value=spread_bounds([[0,10],[5,15]])
        self.assertEqual(value['lower_us'],0)
        self.assertEqual(value['upper_us'],15)

    def test_disjoint_intervals_bound_true_spread(self):
        value=spread_bounds([[0,2],[8,10],[3,7]])
        self.assertEqual(value['lower_us'],6)
        self.assertEqual(value['upper_us'],10)
        for actual in ([0,10,5],[2,8,3]):
            self.assertLessEqual(value['lower_us'],max(actual)-min(actual))
            self.assertGreaterEqual(value['upper_us'],max(actual)-min(actual))

    def test_common_marker_corrects_relative_clock_rate(self):
        value=align_intervals([[60007.2,60007.2]],[1000120,1000120],[1000000,1000000],1000000)
        self.assertAlmostEqual(value[0][0],60000)
        self.assertAlmostEqual(value[0][1],60000)
        widened=align_intervals([[60000,60100]],[999900,1000100],[999900,1000100],1000000)
        self.assertLess(widened[0][0],60000)
        self.assertGreater(widened[0][1],60100)

    def test_invalid_bounds_and_clock_markers_are_rejected(self):
        for intervals in ([],[[2,1]]):
            with self.assertRaises(ValueError):spread_bounds(intervals)
        with self.assertRaises(ValueError):align_intervals([[0,1]],[0,1],[1,2],72000000)

if __name__=='__main__':unittest.main()
