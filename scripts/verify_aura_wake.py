"""Exercise the supplied streaming model with microWakeWord frontend and offline CMU voices."""
import argparse
import hashlib
import json
import subprocess
from pathlib import Path

import numpy as np
from ai_edge_litert.interpreter import Interpreter
from pymicro_features import MicroFrontend


def speech(text, voice):
    audio = subprocess.check_output([
        "ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"flite=text={text}:voice={voice}",
        "-ar", "16000", "-ac", "1", "-f", "s16le", "pipe:1",
    ])
    return np.pad(np.frombuffer(audio, dtype="<i2"), (16000, 16000))


def stream(model, pcm):
    interpreter = Interpreter(model_path=str(model), num_threads=1)
    interpreter.allocate_tensors()
    inp, = interpreter.get_input_details()
    out, = interpreter.get_output_details()
    assert tuple(inp["shape"]) == (1, 3, 40) and inp["dtype"] == np.int8
    assert tuple(out["shape"]) == (1, 1) and out["dtype"] == np.uint8
    np.testing.assert_allclose(inp["quantization"], (26 / 255, -128))
    assert out["quantization"] == (1 / 256, 0)
    frontend = MicroFrontend()
    pending, probabilities = [], []
    for start in range(0, len(pcm) - 159, 160):
        result = frontend.process_samples(pcm[start:start + 160].astype("<i2").tobytes())
        assert result.samples_read == 160
        if not result.features:
            continue
        # Host frontend converts the fixed-point bins to float with a factor of 1/25.6.
        bins = np.rint(np.array(result.features) * 25.6).astype(np.int32)
        pending.append(np.clip((bins * 256 + 333) // 666 - 128, -128, 127))
        if len(pending) == 3:
            interpreter.set_tensor(inp["index"], np.array([pending], dtype=np.int8))
            interpreter.invoke()
            probabilities.append(interpreter.get_tensor(out["index"]).item() / 256)
            pending.clear()
    return np.array(probabilities)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("model", type=Path)
    args = parser.parse_args()
    print("sha256", hashlib.sha256(args.model.read_bytes()).hexdigest())
    clips = {"silence": np.zeros(80000, np.int16),
             "white noise": np.random.default_rng(730).normal(0, 1000, 80000).astype(np.int16)}
    for voice in ["slt", "rms", "awb", "kal"]:
        for phrase in ["Hey Aura", "Hey Ora", "What time is it", "Play the song"]:
            clips[f"{voice} {phrase}"] = speech(phrase, voice)
    results = {}
    for name, clip in clips.items():
        values = stream(args.model, clip)
        results[name] = {"peak": float(values.max()), "peak_3": float(np.convolve(values, [1/3]*3, "valid").max())}
        if name == "slt Hey Aura":
            np.testing.assert_array_equal(values, stream(args.model, clip))
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
