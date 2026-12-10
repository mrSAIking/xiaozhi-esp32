"""Exercise the self-contained notebook engine against the historical model on CPU."""

import json
import sys
import tempfile
import wave
from pathlib import Path

import numpy as np
from mmap_ninja.ragged import RaggedMmap

directory = Path(__file__).parent
notebook = json.loads((directory / "Hey_Aura_Model_Diagnostics.ipynb").read_text(encoding="utf-8"))
code = [cell for cell in notebook["cells"] if "evaluation-engine" in cell["metadata"].get("tags", [])]
assert len(code) == 1
engine = {}
exec(compile("".join(code[0]["source"]), "Notebook evaluation engine", "exec"), engine)

model_dir = Path(sys.argv[1])
output = Path(sys.argv[2])
model = (model_dir / "hey_aura.tflite").read_bytes()
info = engine["inspect_model"](model, (model_dir / "training_parameters.yaml").read_bytes(),
                               (model_dir / "config.json").read_bytes())
pcm = np.pad(engine["speech"]("Hey Aura", "slt"), (16000, 16000))
times, scores = engine["stream"](model, pcm)
reset_times, reset_scores = engine["stream"](model, pcm)
np.testing.assert_array_equal(times, reset_times)
np.testing.assert_array_equal(scores, reset_scores)
assert times[0] == .05
np.testing.assert_allclose(np.diff(times), .03)
assert np.max(scores) > .9
assert np.all((0 <= scores) & (scores < 1))
np.testing.assert_equal(engine["smooth"](np.array([.25, .50, .75]))[-1], .50)

with tempfile.TemporaryDirectory() as tmp:
    manifest = Path(tmp) / "recordings.csv"
    manifest.write_text(
        "file,split,label,category,phrase,speaker,accent,start_s,end_s\n"
        "india.wav,holdout,positive,quiet,Hey Aura,volunteer,Indian English,1,2\n",
        encoding="utf-8")
    with wave.open(str(manifest.with_name("india.wav")), "wb") as file:
        file.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
        file.writeframes(pcm.astype("<i2").tobytes())
    recording, = engine["recording_cases"](tmp)
    assert recording["accent"] == "Indian English" and recording["interval"] == (1, 2)
    np.testing.assert_array_equal(recording["pcm"], pcm)

    # Run the training notebook's data preparation on test audio without fitting a model.
    prep = json.loads((directory / "Hey_Aura_Retraining_And_Comparison.ipynb").read_text(encoding="utf-8"))
    for cell in prep["cells"]:
        if cell["cell_type"] == "code":
            compile("".join(cell["source"]), cell["id"], "exec")
    feature_prep, = [cell for cell in prep["cells"] if "feature-prep" in cell["metadata"].get("tags", [])]
    silence = engine["case"]("Silence", np.zeros(16000, np.int16), source="test", category="noise")
    hard = engine["case"]("Near phrase", pcm, source="test", category="hard")
    scope = dict(engine, fixture_cases=lambda: ())
    workspace = Path(tmp)
    env = {"scope": scope, "workspace": workspace, "development": [recording, silence, hard],
           "validation": [recording, silence, hard]}
    exec(compile("".join(feature_prep["source"]), "Retraining feature prep", "exec"), env)
    positive = RaggedMmap(str(workspace / "features/positive/training/positive_mmap"))
    negative = RaggedMmap(str(workspace / "features/negative/validation_ambient/negative_mmap"))
    assert len(positive) == 3 and positive[0].shape == (398, 40) and positive[0].dtype == np.float32
    assert len(negative) == 1 and negative[0].shape == (98, 40)

traces, rows = engine["evaluate"](model, engine["fixture_cases"]())
metrics = engine["summarize"](rows)
outcome = engine["threshold_outcome"](metrics, rows)
assert len(metrics) == 7 and outcome["recommended"] is None
engine["save_report"](output, info, traces, rows, metrics, outcome)
for index, trace in enumerate(t for t in traces if t[0]["name"] in
                              ("slt Hey Aura 1x quiet", "kal Hey Aura 1x quiet", "slt Play the song")):
    engine["plot_trace"](trace, .85, output / f"trace-{index}.png")
print(json.dumps({"fixture_thresholds": metrics, "selection": outcome}, indent=2))
