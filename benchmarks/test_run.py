import unittest
from unittest.mock import patch

import run


class BenchmarkChecks(unittest.TestCase):
    def test_check_fails_on_rss_regression(self):
        args = ['run.py', '--check', '--runs', '5', '--warmups', '0',
                '--baseline', __file__, '--', __file__]
        base = {'ms': 100, 'rss': 400}
        changed = {'ms': 100, 'rss': 500}
        samples = [base, changed, changed, base] * 2 + [base, changed]
        with patch('sys.argv', args), patch.object(run, 'run_once', side_effect=samples), \
                patch('builtins.print') as output:
            self.assertEqual(run.main(), 1)
            self.assertIn('::error::', output.call_args.args[0])

    def test_invalid_time(self):
        for value in ('nan', 'inf', '0', '-1'):
            with self.assertRaises(RuntimeError):
                run.parse_sample('ms=' + value, 'video')

    def test_thresholds(self):
        self.assertIsNone(run.severity(100, 0, 110, 0))
        self.assertEqual(run.severity(100, 0, 115, 0), 'warning')
        self.assertEqual(run.severity(100, 0, 125, 10), 'warning')
        self.assertEqual(run.severity(100, 2, 125, 1), 'error')

    def test_changed_workload(self):
        for field in ('frames', 'cells', 'geometry', 'count', 'files', 'mode', 'calls'):
            with self.assertRaises(RuntimeError):
                run.check_workload({field: '24'}, {field: '23'})
        run.check_workload({'hash': '42'}, {'hash': '43'})


if __name__ == '__main__':
    unittest.main()
