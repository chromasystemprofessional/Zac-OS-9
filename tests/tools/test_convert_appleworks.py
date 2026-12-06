import importlib.util
import os
import sys
import tempfile
from pathlib import Path

spec = importlib.util.spec_from_file_location("convert", sys.argv[1])
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


def main():
    root = Path(tempfile.mkdtemp())
    for name in ("a.cwk", "b.cws", "c.txt", "d.cwd", "e.cwb"):
        (root / name).write_bytes(b"")
    (root / "sub").mkdir()
    (root / "sub" / "f.cwk").write_bytes(b"")
    found = {path.name for path in tool.documents([root])}
    assert found == {"a.cwk", "b.cws", "d.cwd", "e.cwb", "f.cwk"}, found

    target = tool.unique_path(root, "a", ".odt")
    assert target.name == "a.odt", target
    target.write_bytes(b"x")
    assert tool.unique_path(root, "a", ".odt").name == "a (2).odt"
    print("ok    AppleWorks documents and collision-free target names")


main()
