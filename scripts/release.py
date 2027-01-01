#!/usr/bin/env python3
"""Otomatik sürüm: sıradaki sürüm numarasını, gerekip gerekmediğini ve notlarını son etiketten bu yana
gelen commit'lerden çıkarır. CI (.github/workflows/windows.yml) kullanır; elle de denenebilir:

    python scripts/release.py plan            # ne yayımlanacak? (hiçbir şeyi değiştirmez)
    python scripts/release.py apply 0.6.0     # CMakeLists.txt ve vcpkg.json'daki sürümü yazar
    python scripts/release.py notes 0.6.0     # docs/releases/v0.6.0.md yoksa üretir

Kurallar:
  * Pakete giren dosyalar (SHIPPED) son etiketten beri değişmediyse sürüm çıkmaz: belge, test, sayfa ve
    CI değişiklikleri yeni paket üretmez.
  * CMakeLists.txt'teki sürüm son etiketten büyükse o kullanılır (1.0.0 gibi elle seçilen sürümler).
  * Yoksa commit önekine bakılır: "tür!:" ya da BREAKING CHANGE büyük, "feat:" orta, gerisi yama
    basamağını artırır. 1.0'dan önce kırıcı değişiklik de orta basamağı artırır.
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CMAKE = ROOT / "CMakeLists.txt"
VCPKG = ROOT / "vcpkg.json"
NOTES = ROOT / "docs" / "releases"
SHIPPED = ["src", "assets", "integrations", "packaging", "CMakeLists.txt", "CMakePresets.json", "vcpkg.json",
           "bench/scenes/showcase.photon", "docs/THIRD_PARTY.md", "scripts/package.ps1", "scripts/fetch_deps.ps1",
           "scripts/build_usd.ps1", "scripts/build_ocio.ps1", "scripts/build_openvdb.ps1", "scripts/build_occt.ps1"]
VERSION_RE = re.compile(r"(project\(PhotonEngine VERSION )(\d+\.\d+\.\d+)")
VCPKG_RE = re.compile(r'("version": ")(\d+\.\d+\.\d+)')
SUBJECT_RE = re.compile(r"^(?P<type>[a-z]+)(?:\([^)]*\))?(?P<bang>!)?:\s*(?P<text>.+)$")
SECTIONS = [("feat", "Yenilikler"), ("perf", "Hız"), ("fix", "Düzeltmeler")]


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, check=True, capture_output=True, encoding="utf-8").stdout.strip()


def parse(version):
    return tuple(int(p) for p in version.split("."))


def cmake_version():
    return VERSION_RE.search(CMAKE.read_text(encoding="utf-8")).group(2)


def last_tag(other_than=None):
    """HEAD'den erişilen en büyük vX.Y.Z etiketi (ön sürümler sayılmaz); yoksa None."""
    tags = [t for t in git("tag", "--list", "v*", "--merged", "HEAD").split()
            if re.fullmatch(r"v\d+\.\d+\.\d+", t) and t != other_than]
    return max(tags, key=lambda t: parse(t[1:]), default=None)


def commits(since):
    """(konu, gövde) listesi, yeniden eskiye; birleştirme commit'leri ve sürüm commit'leri hariç."""
    spec = f"{since}..HEAD" if since else "HEAD"
    raw = git("log", "--no-merges", "--format=%s%x1f%b%x1e", spec)
    # partition: git() sondaki ayırıcıyı da kırpar (strip, \x1f'i boşluk sayar), gövdesiz commit'te ayırıcı kalmayabilir.
    pairs = [c.strip("\n").partition("\x1f") for c in raw.split("\x1e") if c.strip()]
    return [(s, b) for s, _, b in pairs if not s.startswith("chore(sürüm)")]


def next_version(current, log):
    major, minor, patch = parse(current)
    kinds = [SUBJECT_RE.match(s) for s, _ in log]
    breaking = any(m and m["bang"] for m in kinds) or any("BREAKING CHANGE" in b for _, b in log)
    if breaking and major > 0:
        return f"{major + 1}.0.0"
    if breaking or any(m and m["type"] == "feat" for m in kinds):
        return f"{major}.{minor + 1}.0"
    return f"{major}.{minor}.{patch + 1}"


def plan():
    tag, cmake = last_tag(), cmake_version()
    if tag is None:
        return True, cmake, "henüz etiket yok"
    if parse(cmake) > parse(tag[1:]):
        return True, cmake, f"CMakeLists.txt sürümü {tag} etiketinden yeni"
    changed = git("diff", "--name-only", f"{tag}..HEAD", "--", *SHIPPED)
    if not changed:
        return False, tag[1:], f"{tag} sonrasında pakete giren bir dosya değişmedi"
    return True, next_version(tag[1:], commits(tag)), f"{tag} sonrasında pakete giren {len(changed.splitlines())} dosya değişti"


def apply(version):
    for path, pattern in ((CMAKE, VERSION_RE), (VCPKG, VCPKG_RE)):
        text = path.read_text(encoding="utf-8")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(pattern.sub(lambda m: m[1] + version, text, count=1))


def notes(version):
    path = NOTES / f"v{version}.md"
    if path.exists():
        return path
    previous = last_tag(other_than=f"v{version}")  # elle atılan etikette HEAD zaten bu sürümdür
    found = {kind: [] for kind, _ in SECTIONS}
    for subject, _ in commits(previous):
        m = SUBJECT_RE.match(subject)
        if m and m["type"] in found:
            text = re.sub(r"\s*\([A-Z]\d+\.\d+[^)]*\)$", "", m["text"]).strip()  # yol haritası kimlikleri: (F4.43)
            line = f"- {text[0].upper()}{text[1:]}"
            if line not in found[m["type"]]:
                found[m["type"]].append(line)
    out = [f"## PhotonEngine {version}", "",
           f"Windows için taşınabilir paket: `PhotonEngine-{version}-win64.zip` dosyasını indirin, bir klasöre açın ve",
           "`photon_app.exe`'yi çalıştırın. Kurulum ve yönetici izni gerekmez.", ""]
    for kind, title in SECTIONS:
        if found[kind]:
            out += [f"### {title}", *found[kind], ""]
    if not any(found.values()):
        out += ["Küçük düzeltmeler ve bakım.", ""]
    if previous:
        out.append(f"[Bütün değişiklikler](https://github.com/MihrimatriX/photon-engine/compare/{previous}...v{version})")
    NOTES.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out).rstrip() + "\n")
    return path


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("plan")
    for name in ("apply", "notes"):
        sub.add_parser(name).add_argument("version", type=lambda v: ".".join(map(str, parse(v))))
    args = ap.parse_args()
    if args.cmd == "plan":
        release, version, why = plan()
        print(f"{'Yayımlanacak: v' + version if release else 'Yeni sürüm yok'} ({why})")
        if os.environ.get("GITHUB_OUTPUT"):
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as f:
                f.write(f"release={str(release).lower()}\nversion={version}\n")
    elif args.cmd == "apply":
        apply(args.version)
    else:
        print(notes(args.version).relative_to(ROOT).as_posix())


if __name__ == "__main__":
    main()
