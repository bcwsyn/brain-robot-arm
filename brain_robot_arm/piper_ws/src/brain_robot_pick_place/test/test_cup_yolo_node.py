"""CPU-only perception contract checks; does not import ROS or load models."""
import importlib.util
import ast
from pathlib import Path
from types import SimpleNamespace
import unittest

path = Path(__file__).resolve().parents[1]/'scripts/cup_yolo_node.py'
spec = importlib.util.spec_from_file_location('cup_yolo_node', path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class CupRuntimeContract(unittest.TestCase):
    def test_ros_time_nanoseconds_is_a_property(self):
        tree = ast.parse(path.read_text())
        self.assertFalse(any(isinstance(node, ast.Call) and
            isinstance(node.func, ast.Attribute) and node.func.attr == 'nanoseconds'
            for node in ast.walk(tree)))

    def test_model_class_is_not_hardcoded(self):
        self.assertEqual(module.cup_classes({41: 'cup', 0: 'person'}), [41])
        self.assertEqual(module.cup_classes(['cup']), [0])
        with self.assertRaises(ValueError):
            module.cup_classes({0: 'bottle'})

    def test_only_one_cup_is_unambiguous(self):
        self.assertEqual(module.unique_detection([], [], 320, 240), (None, 'NO_CUP'))
        box = [20, 30, 60, 150]
        result, reason = module.unique_detection([box], [.9], 320, 240)
        self.assertEqual(reason, 'UNIQUE_CUP')
        self.assertEqual(result['box_xyxy'], box)
        self.assertEqual(module.unique_detection([box, box], [.9, .8], 320, 240)[1],
                         'AMBIGUOUS_MULTIPLE_CUPS')

    def test_bad_detections_never_become_valid(self):
        for boxes, scores in [([[0, 0, 321, 10]], [.9]),
                              ([[20, 0, 10, 10]], [.9]),
                              ([[0, 0, float('nan'), 10]], [.9]),
                              ([[0, 0, 20, 10]], [1.1]),
                              ([[0, 0, 20, 10]], [])]:
            with self.assertRaises(ValueError):
                module.unique_detection(boxes, scores, 320, 240)

    def test_freshness_uses_original_stamp_and_processing_time(self):
        self.assertEqual(module.source_age(2_000_000_000, 1_000_000_000, .2), 1.)
        self.assertEqual(module.source_age(2_000_000_000, 1_900_000_000, .3), .3)
        self.assertIsNone(module.source_age(2_000_000_000, 0))
        self.assertIsNone(module.source_age(2_000_000_000, 3_000_000_000))

    def test_row_padding_and_rgb_order(self):
        image = SimpleNamespace(encoding='rgb8', width=2, height=1, step=8,
                                data=bytes([1, 2, 3, 4, 5, 6, 99, 99]))
        self.assertEqual(module.decode_rgb(image).tolist(), [[[3, 2, 1], [6, 5, 4]]])
        image.encoding = 'bgr8'
        self.assertEqual(module.decode_rgb(image).tolist(), [[[1, 2, 3], [4, 5, 6]]])
        image.step = 5
        with self.assertRaises(ValueError):
            module.decode_rgb(image)


if __name__ == '__main__':
    unittest.main()
