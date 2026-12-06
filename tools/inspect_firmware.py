"""Compare the committed installer images with the current builds.

The images in install/firmware/ are what the browser installer flashes, one per
receiver (ComNav K803, u-blox ZED-F9P), and each is built with the dashboard
embedded into the app partition by tools/embed_html.py. A change in image size
is therefore expected whenever the dashboard changes, and suspicious when
nothing did - so check what is actually inside before committing.

Two things are checked per image, both of which have failed silently before:
  * the image starts with the ESP32 magic byte 0xE9 (an esptool-generated
    factory image, not a merged or truncated file);
  * web/rtk-monitor.html appears inside the image byte for byte, which proves
    the image was rebuilt after the last dashboard edit.

Run from the project root: python tools/inspect_firmware.py
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HTML = os.path.join(ROOT, "web", "rtk-monitor.html")

# (installer image, the PlatformIO build it came from)
IMAGES = [
    ("install/firmware/xiao-c6-ble.bin", ".pio/build/xiao_esp32c6_ble/firmware.factory.bin"),
    ("install/firmware/xiao-c6-f9p.bin", ".pio/build/xiao_esp32c6_f9p/firmware.factory.bin"),
]

ESP_IMAGE_MAGIC = 0xE9


def committed_image(image):
    """The image as of HEAD, or None when it is a new file."""
    out = subprocess.run(["git", "show", f"HEAD:{image}"],
                         cwd=ROOT, capture_output=True)
    return out.stdout if out.returncode == 0 else None


def report(name, image, html):
    """Say whether this image is a valid ESP32 image with this dashboard in it.

    The dashboard is compiled from "\\xNN" escapes (see embed_html.py) into
    plain bytes, so the page sits inside the app image verbatim. Searching for
    its source spelling instead finds nothing and reports a healthy image as
    broken - which is what this script did until it was fixed.
    """
    magic_ok = len(image) > 0 and image[0] == ESP_IMAGE_MAGIC
    embedded = html in image
    head = html[:64]

    print(f"{name}: {len(image)} bytes, ESP32 image signature: "
          f"{'ok' if magic_ok else 'MISSING'}")
    if embedded:
        print("   dashboard embedded: yes")
    elif head in image:
        print("   dashboard embedded: STALE - image holds an older page")
    else:
        print("   dashboard embedded: no - page not in this image at all")
    return magic_ok and embedded


def check(image_rel, factory_rel, html):
    """Verify one installer image against HEAD and against its build dir."""
    image = os.path.join(ROOT, image_rel)
    factory = os.path.join(ROOT, factory_rel)
    if not os.path.exists(image):
        print(f"no image at {image_rel}")
        return False

    current = open(image, "rb").read()
    old = committed_image(image_rel)
    ok = True

    if old is None:
        print("new image - not in HEAD yet")
        ok = report("current  ", current, html)
    else:
        ok = report("committed", old, html) and ok
        print()
        ok = report("current  ", current, html) and ok
        print()
        if old == current:
            print("identical to the committed image - nothing to commit")
        else:
            size_delta = len(current) - len(old)
            print(f"differs from the committed image, {size_delta:+d} bytes")
            n = min(len(old), len(current))
            for i in range(n):
                if old[i] != current[i]:
                    print(f"first difference at offset {i} (0x{i:x})")
                    break

    # The build directory is the source of install/firmware/; a mismatch means
    # the committed copy was not refreshed from the last build.
    if os.path.exists(factory):
        built = open(factory, "rb").read()
        print()
        print(f"build dir: {factory_rel} ({len(built)} bytes)")
        fresh = built == current
        print("   matches install/firmware/:",
              "yes" if fresh else "NO - rebuild and copy")
        ok = ok and fresh
    else:
        print()
        print(f"build dir: {factory_rel} - not built, cannot cross-check")

    return ok


def main():
    html = open(HTML, "rb").read()
    print(f"dashboard source: {len(html)} bytes\n")

    results = []
    for index, (image_rel, factory_rel) in enumerate(IMAGES):
        if index:
            print("\n" + "-" * 60 + "\n")
        results.append(check(image_rel, factory_rel, html))

    return 0 if all(results) else 2


if __name__ == "__main__":
    sys.exit(main())
