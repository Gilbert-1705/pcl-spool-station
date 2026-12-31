# PlatformIO pre-script: generates the LVGL fonts the screens use, with the
# letters of Latin-1 and Latin Extended-A, enough for German, French, Spanish,
# Polish, Czech, Turkish and the like, and Cyrillic for Russian, Ukrainian and
# Bulgarian (LVGL's built-in fonts stop at ASCII).
#
# Sources: Montserrat Medium and Font Awesome 5 as LVGL ships them in
# scripts/built_in_font of lvgl v8.3.11 (both SIL Open Font License 1.1).
# Needs node; lv_font_conv is downloaded and checked against its hash. The fonts are generated once into src/ui/fonts/.
# Also runs on its own (python3 tools/gen_fonts.py), for the screen simulator.
import hashlib
import os
import shutil
import subprocess
import tarfile
import urllib.request

try:
    Import("env")  # noqa: F821  (provided by PlatformIO)
    ROOT = env.subst("$PROJECT_DIR")  # noqa: F821
except NameError:  # run on its own
    ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

LVGL = "https://raw.githubusercontent.com/lvgl/lvgl/v8.3.11/scripts/built_in_font/"
CONV = "lv_font_conv@1.5.2"
# The npm package of the converter. It carries all its dependencies, so this
# one SHA-256 covers everything that runs.
CONV_URL = "https://registry.npmjs.org/lv_font_conv/-/lv_font_conv-1.5.2.tgz"
CONV_SHA256 = "f320bf3e54aec569b0144da32b5ad8e5ac5d98abac64bd4f26ebdc62068c709d"
# SHA-256 of the files at lvgl v8.3.11. A download with another hash is
# refused, so a changed or replaced file never ends up in the firmware.
SOURCES = {
    "Montserrat-Medium.ttf": "421f26b23e2be6b98373d32acd3cb2897b154d4bf0a77d26534ce476e4cbed53",
    "FontAwesome5-Solid+Brands+Regular.woff": "f4e42f6cd69e5dbdcccc0f2f5be136cebde0e427641e45403bf9173a92da95f4",
}
OUT = os.path.join(ROOT, "src", "ui", "fonts")
CACHE = os.path.join(ROOT, ".pio", "font-sources")

TEXT = "0x20-0x7E,0xA0-0x17F,0x400-0x45F,0x2013,0x2014,0x2018-0x201A,0x201C-0x201E,0x2022,0x2026,0x20AC"
# LV_SYMBOL_* the screens use: ok, close, home, settings, left, right, up,
# down, refresh, wifi, warning, edit, plus, minus, keyboard, backspace, save,
# list, upload, download, trash.
SYMBOLS = ("61441,61448,61451,61452,61453,61457,61459,61461,61465,61468,61473,61478,61479,61480,"
           "61502,61507,61512,61515,61516,61517,61521,61522,61523,61524,61543,61544,61550,61552,"
           "61553,61556,61559,61560,61561,61563,61587,61589,61636,61637,61639,61641,61664,61671,"
           "61674,61683,61724,61732,61787,61931,62016,62017,62018,62019,62020,62087,62099,62212,"
           "62189,62810,63426,63650,61483")

FONTS = [
    ("pss_font_16", 16, True),
    ("pss_font_20", 20, True),
    ("pss_font_28", 28, True),
    ("pss_font_56", 56, False),  # the weight: digits, comma, point, minus, g
    ("pss_font_40", 40, "0x20,0x41-0x5A,0x61-0x7A"),  # the name on the boot screen: ASCII letters
]


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def fetch(name, url=None, want=None):
    url = url or LVGL + name
    want = want or SOURCES[name]
    os.makedirs(CACHE, exist_ok=True)
    path = os.path.join(CACHE, name)
    if os.path.exists(path) and sha256(path) == want:
        return path
    print("pss fonts: downloading", name)
    part = path + ".part"
    # The address is a constant pinned to a version and the name comes from
    # this file; the download is checked against its hash before use.
    urllib.request.urlretrieve(url, part)  # nosemgrep: python.lang.security.audit.dynamic-urllib-use-detected.dynamic-urllib-use-detected
    got = sha256(part)
    if got != want:
        os.remove(part)
        raise SystemExit("pss fonts: %s has SHA-256 %s, expected %s" % (name, got, want))
    os.replace(part, path)
    return path


def unpack(archive, dest):
    """Writes the folders and plain files of a package below dest. Links and
    other special entries are left out, a path outside dest is refused."""
    root = os.path.realpath(dest)
    with tarfile.open(archive) as tar:
        for member in tar:
            target = os.path.realpath(os.path.join(root, member.name))
            if os.path.commonpath([root, target]) != root:
                raise SystemExit("pss fonts: unsafe path in package: %s" % member.name)
            if member.isdir():
                os.makedirs(target, exist_ok=True)
            elif member.isfile():
                os.makedirs(os.path.dirname(target), exist_ok=True)
                with tar.extractfile(member) as src, open(target, "wb") as out:
                    shutil.copyfileobj(src, out)


def converter():
    """The path of lv_font_conv, unpacked anew from the checked package."""
    archive = fetch("lv_font_conv-1.5.2.tgz", CONV_URL, CONV_SHA256)
    dest = os.path.join(CACHE, "lv_font_conv-1.5.2")
    shutil.rmtree(dest, ignore_errors=True)
    unpack(archive, dest)
    return os.path.join(dest, "package", "lv_font_conv.js")


def main():
    os.makedirs(OUT, exist_ok=True)
    # Fonts made with other ranges or symbols are made again.
    stamp = os.path.join(OUT, ".ranges")
    wanted = TEXT + "|" + SYMBOLS + "|" + CONV + "|" + ",".join(f[0] for f in FONTS)
    if not os.path.exists(stamp) or open(stamp).read() != wanted:
        for name, _, _ in FONTS:
            path = os.path.join(OUT, name + ".c")
            if os.path.exists(path):
                os.remove(path)
    missing = [f for f in FONTS if not os.path.exists(os.path.join(OUT, f[0] + ".c"))]
    if not missing:
        return
    text = fetch("Montserrat-Medium.ttf")
    icons = fetch("FontAwesome5-Solid+Brands+Regular.woff")
    conv = converter()
    for name, size, full in missing:
        ranges = full if isinstance(full, str) else (TEXT if full else "0x20,0x2C-0x39,0x67")
        cmd = ["node", conv, "--no-compress", "--no-prefilter", "--bpp", "4", "--size", str(size),
               "--font", text, "-r", ranges]
        if full is True:
            cmd += ["--font", icons, "-r", SYMBOLS]
        cmd += ["--format", "lvgl", "--lv-include", "lvgl.h", "--force-fast-kern-format",
                "-o", os.path.join(OUT, name + ".c")]
        print("pss fonts:", name)
        subprocess.check_call(cmd)
    with open(stamp, "w") as f:
        f.write(wanted)


main()
