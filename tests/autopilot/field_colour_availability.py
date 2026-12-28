"""Report actual observed field inputs, independently of proof and publication."""
from __future__ import annotations

import re


def field_colour_availability(text: str) -> dict:
    """Availability alone never authorizes a native terrain submission."""
    epochs = {}
    categories = ('warmup','deferred','blocked','singleton','oversized','invalid','matched')
    keys = ('epoch','views','draws','lastDraw','lastMatch',*categories,'opened','proved','submitted')
    for line in text.splitlines():
        if 'FIELDCOLOR12 availability ' not in line:
            continue
        row = line.split('FIELDCOLOR12 availability ', 1)[1]
        pairs = re.findall(r'\b(\w+)=([^\s]+)', row)
        values = dict(pairs)
        try:
            sample = {key:int(values[key]) for key in keys}
            epoch = sample['epoch']
            previous = epochs.get(epoch)
            if (len(values) != len(pairs) or min(sample.values()) < 0 or not sample['views'] or
                    sample['draws'] != sum(sample[k] for k in categories) or
                    not 0 <= sample['lastMatch'] <= sample['lastDraw'] <= sample['views'] or
                    bool(sample['lastDraw']) != bool(sample['draws']) or
                    bool(sample['lastMatch']) != bool(sample['matched']) or
                    not sample['proved']+sample['submitted'] <= sample['opened'] <= sample['matched'] or
                    (sample['submitted'] and not sample['proved']) or
                    (previous and any(sample[k] < previous[k] for k in keys)) or
                    (epochs and epoch < max(epochs))):
                raise ValueError('inconsistent input counters')
            epochs[epoch] = sample
        except (ValueError, KeyError):
            return dict(status='invalid', observed=False, epochs=list(epochs.values()))
    if not epochs:
        return dict(status='unobserved', observed=False, epochs=[])
    latest = epochs[max(epochs)]
    if latest['submitted']:
        status = 'publication-reported'
    elif latest['proved']:
        status = 'proof-only'
    elif latest['opened']:
        status = 'no-approved-group'
    elif latest['matched']:
        status = 'matched-without-acquisition'
    elif latest['views'] < 120:
        status = 'short-observation'
    elif not latest['draws']:
        status = 'no-field-colour-draws'
    elif latest['draws'] == latest['warmup']:
        status = 'warmup-only'
    elif latest['views']-latest['lastDraw'] >= 120:
        status = 'no-recent-field-colour-draws'
    elif latest['singleton'] == latest['draws']-latest['warmup']:
        status = 'single-mesh-leaves-only'
    else:
        status = 'no-matched-group'
    return dict(status=status, observed=True, epochs=list(epochs.values()))
