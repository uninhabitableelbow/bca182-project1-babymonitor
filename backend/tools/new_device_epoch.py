"""Use this once after the board's flash was erased.

The board then counts boot, seq and event ids from the start again, and the backend would drop every
message as a replay. This tool accepts the new counters. Old data is kept. Run it only for that reason:
it also makes old recorded messages acceptable once.
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from app.config import load
from app.db import Database


def reset(db: Database) -> int:
    with db.tx() as con:
        epoch = int(db.get_meta("epoch") or 0) + 1
        db.set_meta("epoch", str(epoch))
        con.execute("DELETE FROM replay")
    return epoch


if __name__ == "__main__":
    if sys.argv[1:] != ["--yes"]:
        raise SystemExit(f"{__doc__}\nRun again with --yes to do it.")
    cfg = load()
    print("new device epoch:", reset(Database(cfg.db_path, cfg.device_id)))
