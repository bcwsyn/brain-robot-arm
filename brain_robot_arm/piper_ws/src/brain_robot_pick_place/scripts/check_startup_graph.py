#!/usr/bin/env python3
"""Passive, batched ROS graph readiness check; no publishers or service calls.

Graph presence is NOT evidence of fresh sensor/robot data. The launcher must
still run its typed image, joint-feedback, TF and scene checks before motion.
"""
import argparse
import json
import math
import time


def missing_requirements(node, nodes, services):
    # Read every requirement from the current graph on every pass: never
    # accumulate an already-disappeared node as ready.
    actual_nodes = {
        namespace.rstrip('/') + '/' + name
        for name, namespace in node.get_node_names_and_namespaces()
    }
    actual_services = {name for name, _types in node.get_service_names_and_types()}
    return {
        'nodes': sorted(set(nodes) - actual_nodes),
        'services': sorted(set(services) - actual_services),
    }


def wait_until_ready(node, nodes, services, timeout, spin, ok,
                     clock=time.monotonic):
    deadline = clock() + timeout
    while True:
        missing = missing_requirements(node, nodes, services)
        if not ok():
            return False, missing
        if not any(missing.values()):
            return True, missing
        remaining = deadline - clock()
        if remaining <= 0:
            return False, missing
        spin(node, timeout_sec=min(.1, remaining))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--node', action='append', default=[])
    parser.add_argument('--service', action='append', default=[])
    parser.add_argument('--timeout', type=float, default=45)
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error('timeout must be finite and positive')
    if not args.node and not args.service:
        parser.error('at least one node or service is required')
    if any(not name.startswith('/') for name in args.node + args.service):
        parser.error('requirements must use absolute ROS names')
    import rclpy
    started = time.monotonic()
    rclpy.init(args=[])
    node = rclpy.create_node('passive_startup_graph_check')
    try:
        passed, missing = wait_until_ready(
            node, args.node, args.service, args.timeout,
            rclpy.spin_once, rclpy.ok)
        print(json.dumps({
            'success': passed, 'missing': missing,
            'elapsed_s': time.monotonic() - started,
            'motion_commands': 0,
            'graph_only_not_fresh_feedback': True,
        }), flush=True)
        return 0 if passed else 2
    finally:
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


if __name__ == '__main__':
    raise SystemExit(main())
