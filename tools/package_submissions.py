"""Build separate reproducible source ZIPs; never include local build artifacts."""
import hashlib
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parents[1]
CORE = ["CreatAndSchedule.c", "hospital.h", "memory.c", "memory.h", "input.c",
        "integrated.c", "integrated.h", "resources.c", "resources.h", "experiments.c", ".gitignore"]


def create(checkpoint):
    a2 = checkpoint == "Assignment2"
    entries = {name: (ROOT/name).read_bytes() for name in CORE}
    entries["Makefile"] = (ROOT/("Makefile.a2" if a2 else "Makefile")).read_bytes()
    entries["Makefile.a2"] = (ROOT/"Makefile.a2").read_bytes()
    entries["README.md"] = (ROOT/("docs/ASSIGNMENT2.md" if a2 else "README.md")).read_bytes()
    for folder in ["samples", "tests", "tools", "docs", "dashboard"]:
        if a2 and folder == "dashboard":
            continue
        for path in sorted((ROOT/folder).rglob("*")):
            if not path.is_file() or path.suffix not in {".txt", ".csv", ".py", ".c", ".md", ".html", ".css", ".js"}:
                continue
            name = path.relative_to(ROOT).as_posix()
            if a2 and (name.startswith("samples/final/") or
                       path.name in {"FINAL_PROJECT.md", "JOINT_PRESENTATION.md"}):
                continue
            entries[name] = path.read_bytes()
    # The manifest covers actual archive contents, including checkpoint overrides.
    manifest = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n"
                       for name, data in sorted(entries.items()))
    entries["MANIFEST.sha256"] = manifest.encode()
    output = ROOT/"submissions"/f"{checkpoint}_Hospital.zip"
    output.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(entries.items()):
            info = zipfile.ZipInfo(f"{checkpoint}/{name}", date_time=(2026,11,21,0,0,0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            archive.writestr(info, data)
    print(f"{output}: {len(entries)} files, {output.stat().st_size} bytes")


if __name__ == "__main__":
    create("Assignment2")
    create("FinalProject")
