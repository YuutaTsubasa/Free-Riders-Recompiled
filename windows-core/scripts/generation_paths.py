"""Reject generated outputs beneath the shared private junction."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def generation_path(path):
    path = Path(path).resolve()
    if (ROOT/'private').resolve() in (path, *path.parents):
        raise ValueError('generation must not write under shared private')
    return path
