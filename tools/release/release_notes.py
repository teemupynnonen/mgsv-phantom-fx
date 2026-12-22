"""Checks a version is ready to release and writes its release notes, laid out as 2.0.0's were.

  release_notes.py <version> <notes file>

Fails unless CMakeLists.txt's project version is <version> and CHANGELOG.md has a "## <version>" section. The notes
are release_notes_template.md with the section's "New" bullets, each cut to its bold lead, as "What's new". A person
finishes them in the draft release: the new bullets' summary, a "Settings change" line when a setting moved, and the
contributors.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def section(changelog, version):
    match = re.search(rf"^## {re.escape(version)}\s*$(.*?)(?=^## |\Z)", changelog, re.M | re.S)
    if not match:
        sys.exit(f"CHANGELOG.md has no '## {version}' section: cut the release there first.")
    return match.group(1)


def whats_new(body):
    new = re.search(r"^### New\s*$(.*?)(?=^### |\Z)", body, re.M | re.S)
    leads = re.findall(r"^- \*\*(.+?)\*\*", new.group(1), re.M) if new else []
    if not leads:
        sys.exit("The changelog section has no bold bullets under '### New'.")
    return "\n".join(f"- **{lead.rstrip('.')}**" for lead in leads)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    version, out = sys.argv[1], Path(sys.argv[2])
    declared = re.search(r"project\(PhantomFX VERSION ([\d.]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    if not declared or declared.group(1) != version:
        sys.exit(f"CMakeLists.txt's version is {declared.group(1) if declared else 'missing'}, not {version}.")
    changelog = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    template = (Path(__file__).with_name("release_notes_template.md")).read_text(encoding="utf-8")
    out.write_text(template.replace("{whats_new}", whats_new(section(changelog, version))).replace("{version}", version), encoding="utf-8", newline="\n")
    print(f"Wrote {out}")


main()
