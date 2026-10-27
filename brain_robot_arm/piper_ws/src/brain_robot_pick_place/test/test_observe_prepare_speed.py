"""Execute the production duration expression; no ROS/CAN/robot connections."""
from pathlib import Path
import os
import subprocess

import yaml

ROOT = Path(__file__).parents[1]
SOURCE = Path(os.environ.get('BRAIN_ROBOT_PREPARE_SOURCE_UNDER_TEST', str(ROOT / 'src/visual_search_controller.cpp')))
CONFIG = ROOT.parent / 'brain_robot_ball_pick/config/cube_task_real.yaml'


def test_production_duration_is_five_times_faster_for_observation_and_zero_reset(tmp_path):
    source = SOURCE.read_text()
    expression = 'const double prepare_speed_multiplier = ' + source.split(
        'const double prepare_speed_multiplier = ', 1)[1].split('auto make_duration', 1)[0]
    program = '''#include <algorithm>
#include <cmath>
double duration(double max_delta, bool zero_reset, double observe_prepare_speed_multiplier_) {
''' + expression + '''return duration_s;
}
int main() {
  for (double delta : {0., .1, .4, 1., 3., 6.}) {
    const auto old=std::max(20., delta/.02);
    if (std::abs(duration(delta,false,5.)-old/5.)>1e-10) return 1;
    if (std::abs(duration(delta,true,5.)-old/5.)>1e-10) return 2;
    if (std::abs(duration(delta,false,1.)-old)>1e-10) return 3;
    if (delta/duration(delta,false,5.)>.1000000001) return 4;
    if (delta/duration(delta,true,5.)>.1000000001) return 5;
    if (std::abs(duration(delta,true,1.)-old/5.)>1e-10) return 6;
  }
}
'''
    cpp = tmp_path / 'actual_observe_duration.cpp'
    binary = tmp_path / 'actual_observe_duration'
    cpp.write_text(program)
    subprocess.run(['c++', '-std=c++17', str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


def test_real_configuration_and_original_path_guards():
    source = SOURCE.read_text()
    config = yaml.safe_load(CONFIG.read_text())
    assert config['visual_search_controller']['ros__parameters'][
        'observe_prepare_speed_multiplier'] == 5.0
    assert '"observe_prepare_speed_multiplier", 1.0)' in source
    assert '!std::isfinite(observe_prepare_speed_multiplier_)' in source
    assert 'observe_prepare_speed_multiplier_ < 1.0 || observe_prepare_speed_multiplier_ > 5.0' in source
    prepare = source.split('void PrepareWorker()', 1)[1].split('bool CallServoService(', 1)[0]
    assert prepare.index('if (backend_ == "piper")') < prepare.index(
        'const double prepare_speed_multiplier =')
    assert 'std::ceil(max_delta / prepare_max_joint_step_rad_)' in prepare
    assert '(prepare_positions[index] - current_positions[index]) * ratio' in prepare
    assert 'point.time_from_start = make_duration(duration_s * ratio);' in prepare
    assert 'std::chrono::duration<double>(prepare_execution_timeout_s_)' in prepare
    assert 'joint_position_tolerance_' in prepare
