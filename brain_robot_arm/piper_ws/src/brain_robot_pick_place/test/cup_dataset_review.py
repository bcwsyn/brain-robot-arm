#!/usr/bin/env python3
"""Local reviewed YOLO dataset; no network, camera, ROS or robot interfaces."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct


def png_size(path):
    with path.open('rb') as stream:
        header = stream.read(24)
    if len(header) != 24 or header[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('Expected original PNG')
    return struct.unpack('>II', header[16:24])


def detection_counts(predicted, truth, minimum_iou=.5):
    """One-to-one matching; a background box is not a successful cup detection."""
    if not 0 < minimum_iou <= 1:
        raise ValueError('Invalid IoU threshold')
    unused = set(range(len(truth)))
    matched = 0
    for box in predicted:
        best_index, best_score = None, 0.
        for index in unused:
            other = truth[index]
            overlap = max(0, min(box[2], other[2])-max(box[0], other[0])) * max(
                0, min(box[3], other[3])-max(box[1], other[1]))
            union = (box[2]-box[0])*(box[3]-box[1]) + (
                other[2]-other[0])*(other[3]-other[1]) - overlap
            score = overlap / union if union > 0 else 0.
            if score > best_score:
                best_index, best_score = index, score
        if best_index is not None and best_score >= minimum_iou:
            unused.remove(best_index)
            matched += 1
    return {'tp': matched, 'fp': len(predicted)-matched, 'fn': len(truth)-matched}


def validate(records):
    groups, hashes, paths = {}, {}, set()
    for row in records:
        path = Path(row['path']).resolve()
        split, group = row['split'], row['view_group']
        if split not in ('train', 'val', 'test') or not group or not row.get('reviewed'):
            raise ValueError('Explicit reviewed annotation, split and view group required')
        if group in groups and groups[group] != split:
            raise ValueError('View group crosses splits')
        groups[group] = split
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if digest != row['sha256']:
            raise ValueError('Source hash mismatch')
        if path in paths:
            raise ValueError('Repeated image path')
        if digest in hashes and hashes[digest] != split:
            raise ValueError('Identical image crosses splits')
        paths.add(path)
        hashes[digest] = split
        width, height = png_size(path)
        if row['presence'] not in ('cup', 'background'):
            raise ValueError('Unreviewed/uncertain samples must not enter dataset')
        boxes = row['boxes_xyxy']
        if (row['presence'] == 'cup') != bool(boxes):
            raise ValueError('Presence/box inconsistency')
        for box in boxes:
            if len(box) != 4 or not all(math.isfinite(v) for v in box):
                raise ValueError('Invalid bounding box')
            x1, y1, x2, y2 = box
            if not (0 <= x1 < x2 <= width and 0 <= y1 < y2 <= height):
                raise ValueError('Bounding box outside source image')
    if not any(r['split'] == 'train' and r['boxes_xyxy'] for r in records):
        raise ValueError('Training requires a reviewed positive')


def build(spec, output):
    validate(spec['images'])
    if output.exists():
        raise FileExistsError(output)
    output.mkdir(parents=True)
    for index, row in enumerate(spec['images']):
        split = row['split']
        images, labels = output/'images'/split, output/'labels'/split
        images.mkdir(parents=True, exist_ok=True)
        labels.mkdir(parents=True, exist_ok=True)
        src = Path(row['path'])
        width, height = png_size(src)
        name = f'{index:03}'
        shutil.copyfile(src, images/(name+'.png'))
        lines = []
        for x1, y1, x2, y2 in row['boxes_xyxy']:
            lines.append(f'0 {(x1+x2)/2/width:.8f} {(y1+y2)/2/height:.8f} '
                         f'{(x2-x1)/width:.8f} {(y2-y1)/height:.8f}')
        (labels/(name+'.txt')).write_text('\n'.join(lines)+('\n' if lines else ''))
    data = {'path': str(output.resolve()), 'train': 'images/train',
            'val': 'images/val', 'test': 'images/test', 'names': {0: 'cup'}}
    # JSON is a YAML subset, accepted by Ultralytics' dataset YAML loader.
    (output/'dataset.yaml').write_text(json.dumps(data, indent=2))
    (output/'reviewed_manifest.json').write_text(json.dumps(spec, indent=2))
    return data


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('annotations', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = build(json.loads(args.annotations.read_text()), args.output)
    print(json.dumps({'dataset': str(args.output), 'classes': result['names']}))
