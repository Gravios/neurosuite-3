"""ndm_autoklusta's model is a .npz of its training store, not a pickle (2026-12-21).

1. save_model writes numbers and text only (no member of the .npz holds objects), and load_bundle
   fits from it classifiers whose predictions are those of the classifiers train fitted (the fit is
   deterministic).
2. A model from before (<key>.curatemodel.joblib, a pickle) is refused, and nothing in it runs,
   unless NEUROSUITE_AUTOKLUSTA_TRUST_PICKLE=1; NEGATIVE CONTROL: joblib.load of the same file runs
   the code in it.  With the variable the old model is read and converted to the .npz beside it,
   the old file left as it was; the next read takes the .npz without the variable.
3. model_paths: .npz <-> .joblib, a name ending in neither has no old model.
4. A model trained on other features is refused (ModelError).

Skipped when python3 lacks scikit-learn or joblib.
"""
import json
import os
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "scripts"))
try:
    import joblib  # noqa: F401  (the old models' format, for the conversion and the control)
    import sklearn  # noqa: F401
except ImportError:
    print("SKIPPED: scikit-learn or joblib missing")
    sys.exit(0)
import process_autoklusta as ak  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print(("  ok:   " if ok else "  FAIL: ") + what)
    fails += not ok


class Payload:
    """Writes a marker file when unpickled: what a hostile model file could do."""

    def __init__(self, marker):
        self.marker = marker

    def __reduce__(self):
        return (Path.write_text, (Path(self.marker), "ran"))


def object_members(path):
    from numpy.lib import format as fmt
    out = []
    with zipfile.ZipFile(path) as z:
        for n in z.namelist():
            with z.open(n) as fh:
                v = fmt.read_magic(fh)
                dt = (fmt.read_array_header_1_0 if v == (1, 0) else fmt.read_array_header_2_0)(fh)[2]
                if dt.hasobject:
                    out.append(n)
    return out


def a_store(seed=0):
    rng = np.random.default_rng(seed)
    st = ak.empty_store()
    for kind, nf, n in (("cluster", len(ak.CLUSTER_FEATURES), 120), ("merge", len(ak.MERGE_FEATURES), 90),
                        ("split", len(ak.SPLIT_FEATURES), 60)):
        X = rng.normal(size=(n, nf))
        X[rng.random(X.shape) < 0.05] = np.nan                  # the features may be missing
        y = (np.nan_to_num(X[:, 0]) + 0.5 * rng.normal(size=n) > 0).astype(int)
        st[f"{kind}_X"] = X.tolist()
        st[f"{kind}_y"] = y.tolist()
        st[f"{kind}_g"] = [f"s{i % 3}:{1 + i % 2}" for i in range(n)]
    st["seen_groups"] = ["s0:1", "s1:2", "s2:1"]
    st["split_seen"] = ["s0:1"]
    return st


CONFIG = dict(noise_clusters=[0, 1], refractory_ms=2.0, keep_threshold=0.5, merge_threshold=0.5,
              split_purity=0.8, split_threshold=0.5)
tmp = tempfile.mkdtemp(prefix="akmodel-")
os.environ.pop(ak.TRUST_PICKLE_ENV, None)

print("1. the model is the store, and reads back as the same classifiers")
store = a_store()
fitted = {k: ak.fit_classifier(k, store[f"{k}_X"], store[f"{k}_y"], store[f"{k}_g"], verbose=False)
          for k in ak.MODEL_KINDS}
path = os.path.join(tmp, "default.curatemodel.npz")
ak.save_model(path, store, CONFIG)
check(not object_members(path), "the .npz holds no objects (loads with allow_pickle=False)")
b = ak.load_bundle(path)
same = all(np.array_equal(fitted[k].predict_proba(np.asarray(store[f"{k}_X"]))[:, 1],
                          b[f"{k}_clf"].predict_proba(np.asarray(store[f"{k}_X"]))[:, 1]) for k in ak.MODEL_KINDS)
check(same, "the classifiers fitted from the file predict what train's did, exactly")
check(b["config"] == CONFIG and b["store"]["seen_groups"] == store["seen_groups"]
      and b["store"]["cluster_g"] == store["cluster_g"], "the configuration and the store come back")
empty = ak.empty_store()
ak.save_model(os.path.join(tmp, "empty.curatemodel.npz"), empty, CONFIG)
st2, _ = ak.read_store(os.path.join(tmp, "empty.curatemodel.npz"))
check(st2["cluster_y"] == [] and st2["merge_X"] == [], "an empty store round-trips")

print("2. an old pickled model")
marker = os.path.join(tmp, "PWNED")
old = os.path.join(tmp, "hostile.curatemodel.joblib")
joblib.dump(dict(store=Payload(marker)), old)
try:
    ak.load_bundle(os.path.join(tmp, "hostile.curatemodel.npz"))
    check(False, "an old pickled model is refused without the variable")
except ak.ModelError as e:
    check(ak.TRUST_PICKLE_ENV in str(e) and "reset=true" in str(e), "an old pickled model is refused, saying how to convert it")
check(not os.path.exists(marker), "and nothing in it ran")
joblib.load(old)  # ndm-lint: allow-pickle (the control: it runs the hostile file)
check(os.path.exists(marker), "control: joblib.load of the file runs the code in it")
os.remove(marker)
legacy = os.path.join(tmp, "mine.curatemodel.joblib")
joblib.dump(dict(version=4, cluster_clf=fitted["cluster"], merge_clf=fitted["merge"], split_clf=fitted["split"],
                 store=store, config=CONFIG), legacy)
os.environ[ak.TRUST_PICKLE_ENV] = "1"
b = ak.load_bundle(os.path.join(tmp, "mine.curatemodel.npz"))
del os.environ[ak.TRUST_PICKLE_ENV]
conv = os.path.join(tmp, "mine.curatemodel.npz")
check(b is not None and os.path.isfile(conv) and not object_members(conv) and os.path.isfile(legacy),
      "with the variable: read, converted to the .npz beside it, the old file left")
b2 = ak.load_bundle(legacy)                       # a modelPath naming the old file: the .npz beside it
check(b2["store"]["cluster_y"] == store["cluster_y"]
      and np.array_equal(b2["cluster_clf"].predict(np.asarray(store["cluster_X"])),
                         fitted["cluster"].predict(np.asarray(store["cluster_X"]))),
      "the next read takes the .npz, without the variable, and predicts as before")

print("3. model_paths")
check(ak.model_paths("/m/k.curatemodel.npz") == ("/m/k.curatemodel.npz", "/m/k.curatemodel.joblib")
      and ak.model_paths("/m/k.curatemodel.joblib") == ("/m/k.curatemodel.npz", "/m/k.curatemodel.joblib")
      and ak.model_paths("/m/model") == ("/m/model", None), ".npz <-> .joblib; another name has no old model")

print("4. other features")
with np.load(path, allow_pickle=False) as z:
    arrays = {k: z[k] for k in z.files}
meta = json.loads(str(arrays["meta"]))
meta["features"]["cluster"] = meta["features"]["cluster"][:-1] + ["something_else"]
arrays["meta"] = np.array(json.dumps(meta))
other = os.path.join(tmp, "other.curatemodel.npz")
with open(other, "wb") as fh:
    np.savez(fh, **arrays)
try:
    ak.load_bundle(other)
    check(False, "a model of other features is refused")
except ak.ModelError as e:
    check("reset=true" in str(e), "a model of other features is refused")

shutil.rmtree(tmp, ignore_errors=True)
print("PASS" if not fails else f"FAIL ({fails})")
sys.exit(1 if fails else 0)
