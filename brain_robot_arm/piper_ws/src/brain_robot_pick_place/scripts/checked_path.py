"""Pure checked-polyline time cursor. No robot or ROS dependencies.

Advance on one original segment only; never independently clip six axes,
skip a corner, or accrue motion time while feedback/output is unavailable.
The caller commits a proposal only after its output gates accept it.
"""
import math


class CheckedPath:
    def __init__(self, samples, max_velocity, lead):
        self.samples = [(float(t), tuple(float(v) for v in q)) for t, q in samples]
        if not self.samples or max_velocity <= 0. or lead <= 0.:
            raise ValueError('invalid checked path configuration')
        if any(len(q) != len(self.samples[0][1]) or not all(math.isfinite(v) for v in (t, *q))
               for t, q in self.samples):
            raise ValueError('invalid checked path sample')
        if any(b[0] <= a[0] for a, b in zip(self.samples, self.samples[1:])):
            raise ValueError('path time must increase')
        self.max_velocity, self.lead = max_velocity, lead
        self.segment, self.alpha = 0, 0.

    def current(self):
        if self.segment >= len(self.samples)-1:
            return self.samples[-1][1]
        _, a = self.samples[self.segment]
        _, b = self.samples[self.segment+1]
        return tuple(u+self.alpha*(v-u) for u, v in zip(a, b))

    def propose(self, dt, actual):
        """Return (on-path q, proposed segment, alpha), without changing cursor."""
        current = self.current()
        if (len(actual) != len(current) or not all(math.isfinite(v) for v in actual)
                or not math.isfinite(dt) or dt < 0.):
            raise ValueError('invalid actual state or time budget')
        if any(abs(q-m) > self.lead+1e-12 for q, m in zip(current, actual)):
            raise ValueError('actual state incompatible with last checked path target')
        if self.segment >= len(self.samples)-1:
            return current, self.segment, self.alpha
        t0, start = self.samples[self.segment]
        t1, end = self.samples[self.segment+1]
        # Shared progress preserves the original joint-space line exactly.
        speed = max(abs(v-u)/(t1-t0) for u, v in zip(start, end))
        ratio = min(1., self.max_velocity/speed) if speed > 0. else 1.
        advance = min(1.-self.alpha, dt*ratio/(t1-t0))
        for q, v, m in zip(current, end, actual):
            direction = v-q
            if direction > 0.:
                advance = min(advance, max(0., (m+self.lead-q)*(1.-self.alpha)/direction))
            elif direction < 0.:
                advance = min(advance, max(0., (q-(m-self.lead))*(1.-self.alpha)/(-direction)))
        alpha = min(1., self.alpha+advance)
        if alpha >= 1.-1e-14:
            return end, self.segment+1, 0.
        q = tuple(u+alpha*(v-u) for u, v in zip(start, end))
        return q, self.segment, alpha

    def commit(self, proposal):
        _, self.segment, self.alpha = proposal

    def finished(self):
        return self.segment >= len(self.samples)-1
