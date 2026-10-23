import copy
import hashlib
from pathlib import Path
import struct
import tempfile
import unittest

from cup_dataset_review import build, validate, detection_counts


class DatasetChecks(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.image = self.root/'source.png'
        # Header fixture only: validation tests do not pretend to decode pixels.
        self.image.write_bytes(b'\x89PNG\r\n\x1a\n'+b'\x00'*8+struct.pack('>II',320,240))
        self.row = dict(path=str(self.image), sha256=hashlib.sha256(self.image.read_bytes()).hexdigest(),
                        split='train', view_group='scene1', reviewed=True,
                        presence='cup', boxes_xyxy=[[10,20,50,100]])

    def tearDown(self):
        self.tmp.cleanup()

    def test_valid_and_background(self):
        other=copy.deepcopy(self.row)
        other['path']=str(self.root/'negative.png')
        Path(other['path']).write_bytes(self.image.read_bytes()+b'background')
        other.update(sha256=hashlib.sha256(Path(other['path']).read_bytes()).hexdigest(),
                     presence='background', boxes_xyxy=[])
        validate([self.row,other])

    def test_hash_change(self):
        self.row['sha256']='wrong'
        with self.assertRaisesRegex(ValueError,'hash'):validate([self.row])

    def test_bad_boxes(self):
        for box in ([50,20,10,100],[0,0,321,240],[0,0,float('nan'),1]):
            r=copy.deepcopy(self.row);r['boxes_xyxy']=[box]
            with self.assertRaises(ValueError):validate([r])

    def test_unknown_not_negative(self):
        self.row['presence']='unknown'
        with self.assertRaises(ValueError):validate([self.row])

    def test_missing_review(self):
        self.row['reviewed']=False
        with self.assertRaises(ValueError):validate([self.row])

    def test_group_leak(self):
        r=copy.deepcopy(self.row);r['split']='val'
        with self.assertRaisesRegex(ValueError,'group'):validate([self.row,r])

    def test_hash_leak(self):
        r=copy.deepcopy(self.row);r.update(split='test',view_group='different',path=str(self.root/'copy.png'))
        Path(r['path']).write_bytes(self.image.read_bytes())
        with self.assertRaisesRegex(ValueError,'Identical'):validate([self.row,r])

    def test_export_and_no_overwrite(self):
        dest=self.root/'dataset'
        build({'images':[self.row]},dest)
        self.assertEqual((dest/'labels/train/000.txt').read_text(),
                         '0 0.09375000 0.25000000 0.12500000 0.33333333\n')
        with self.assertRaises(FileExistsError):build({'images':[self.row]},dest)

    def test_wrong_background_box_is_not_success(self):
        result=detection_counts([[240,200,275,239]],[[178,56,261,153]])
        self.assertEqual(result,dict(tp=0,fp=1,fn=1))

    def test_duplicate_prediction_matches_once(self):
        self.assertEqual(detection_counts([[10,20,50,100]]*2,[[10,20,50,100]]),
                         dict(tp=1,fp=1,fn=0))

    def test_empty_background_and_missed_target(self):
        self.assertEqual(detection_counts([],[]),dict(tp=0,fp=0,fn=0))
        self.assertEqual(detection_counts([],[[10,20,50,100]]),dict(tp=0,fp=0,fn=1))


if __name__=='__main__':unittest.main()
