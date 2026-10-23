#!/usr/bin/env python3
"""Offline, reviewed-box evaluation; no device/ROS imports or model deployment."""
import argparse
import hashlib
import json
from pathlib import Path
import time

from cup_dataset_review import validate, detection_counts


def evaluate(weights, annotations, output, confidence=.25):
    if output.exists():
        raise FileExistsError(output)
    spec = json.loads(annotations.read_text())
    validate(spec['images'])
    from ultralytics import YOLO
    import torch
    torch.set_num_threads(1)
    model = YOLO(str(weights))
    classes = [int(k) for k, name in model.names.items() if name == 'cup']
    if not classes:
        raise ValueError('Model has no explicit cup class')
    rows, summaries = [], {}
    output.mkdir(parents=True)
    for index, row in enumerate(spec['images']):
        start = time.perf_counter()
        result = model.predict(row['path'], classes=classes, conf=confidence,
                               imgsz=320, device='cpu', verbose=False)[0]
        elapsed = time.perf_counter() - start
        boxes = result.boxes.xyxy.cpu().tolist()
        counts = detection_counts(boxes, row['boxes_xyxy'])
        total = summaries.setdefault(row['split'], dict(tp=0, fp=0, fn=0, images=0))
        total['images'] += 1
        for key in counts:
            total[key] += counts[key]
        rows.append(dict(path=row['path'], source_sha256=row['sha256'], split=row['split'],
                         group=row['view_group'], ground_truth=row['boxes_xyxy'], predicted=boxes,
                         confidences=result.boxes.conf.cpu().tolist(), seconds=elapsed, **counts))
        result.save(filename=str(output/f'{index:03}_{row["split"]}.jpg'))
    for total in summaries.values():
        total['precision'] = total['tp']/(total['tp']+total['fp']) if total['tp']+total['fp'] else None
        total['recall'] = total['tp']/(total['tp']+total['fn']) if total['tp']+total['fn'] else None
    report = dict(model=str(weights), sha256=hashlib.sha256(weights.read_bytes()).hexdigest(),
                  cup_classes=classes, confidence=confidence, imgsz=320, match_iou=.5,
                  limitations=spec['limitations'], summary=summaries, records=rows,
                  production_changed=False, hardware_access=False)
    (output/'evaluation.json').write_text(json.dumps(report, indent=2))
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('weights', type=Path)
    parser.add_argument('annotations', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    print(json.dumps(evaluate(args.weights, args.annotations, args.output)['summary']))
