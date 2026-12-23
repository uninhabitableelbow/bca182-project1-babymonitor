"""Pre-script: tells the firmware which classifier weights it contains.

The first line of ../ml/export/cry_model_data.h says where the weights come from. While it contains the word
UNTRAINED the firmware is built with CRY_MODEL_UNTRAINED=1 and says so on the console.
"""
from pathlib import Path

Import("env")

path = Path(env.subst("$PROJECT_DIR")).parent / "ml" / "export" / "cry_model_data.h"
line = ""
if path.exists():
    with path.open(encoding="utf-8", errors="replace") as f:
        line = f.readline()
untrained = "UNTRAINED" in line.upper()
env.Append(CPPDEFINES=[("CRY_MODEL_UNTRAINED", int(untrained))])
print("classifier weights:", "file missing" if not line else "UNTRAINED placeholder" if untrained else "trained")
