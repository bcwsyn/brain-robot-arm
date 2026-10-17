"""Bounded receive-only SDK check; both send paths fail closed."""
import argparse
from pathlib import Path
import sys

sys.path.append('/home/johnwick/.local/lib/python3.10/site-packages')
sys.path.insert(0, '/mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/test')
from piper_sdk.hardware_port.can_encapsulation import C_STD_CAN
from can.interfaces.socketcan.socketcan import SocketcanBus
from collect_calibration_sdk import collect


def refuse(*args, **kwargs):
    raise RuntimeError('Read-only capture forbids CAN send')


C_STD_CAN.SendCanMessage = refuse
SocketcanBus.send = refuse
parser = argparse.ArgumentParser()
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
raise SystemExit(collect(args.output, 6.0))
