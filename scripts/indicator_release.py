import base64
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import ssl
import sys
import tarfile
import time
import zipfile


CLIENT = Path("src/game/client/components/bestclient")
PACKAGES = ("windows", "linux", "macos")
ANDROID_ABIS = ("armeabi-v7a", "arm64-v8a", "x86", "x86_64")
MOBILE = tuple("android-" + abi for abi in ANDROID_ABIS)


def voice_header():
    code = os.environ.get("OFFICIAL_CODE", "")
    if not code or any(ch in code for ch in ('\0', '\n', '\r', '"', '\\')):
        raise ValueError("Missing or invalid BESTCLIENT_OFFICIAL_CODE")
    Path("versioninfo.h").write_text(f'#define BESTCLIENT_OFFICIAL_CODE "{code}"\n', encoding="utf-8")


def prepare(mobile=False):
    with zipfile.ZipFile("artifacts/BestClient-windows.zip") as archive:
        exe, = [name for name in archive.namelist() if Path(name).name == "DDNet.exe"]
        with archive.open(exe) as stream:
            manifest("windows", stream)
    with tarfile.open("artifacts/BestClient-linux.tar.xz", "r:xz") as archive:
        exe, = [entry for entry in archive if entry.isfile() and Path(entry.name).name == "DDNet"]
        with archive.extractfile(exe) as stream:
            manifest("linux", stream)
    with Path("artifacts/indicator-macos").open("rb") as stream:
        manifest("macos", stream)
    if mobile:
        with zipfile.ZipFile("artifacts/BestClient-android.apk") as archive:
            for abi in ANDROID_ABIS:
                entry, = [item for item in archive.infolist() if item.filename == f"lib/{abi}/libDDNet.so"]
                with archive.open(entry) as stream:
                    manifest("android-" + abi, stream)


def manifest(package, stream):
    platform, _, abi = package.partition("-")
    architecture = abi or ("universal" if platform == "macos" else "x86_64")
    version = re.search(r'^#define BESTCLIENT_VERSION "([^"]+)"$',
                        (CLIENT / "version.h").read_text(encoding="utf-8"), re.M)[1]
    if int(re.match(r"\d+", version)[0]) < 4:
        raise ValueError("Expected BestClient 4 or newer")
    digest = hashlib.sha256()
    blocks = []
    size = 0
    while block := stream.read(65536):
        size += len(block)
        digest.update(block)
        blocks.append(hashlib.sha256(block).hexdigest())
    if not size:
        raise ValueError(f"Empty {platform} executable")
    record = dict(edition="bestclient", platform=platform, architecture=architecture,
                  commit=os.environ["GITHUB_SHA"], version=version, size=size,
                  sha256=digest.hexdigest(), blocks=blocks)
    Path(f"artifacts/{package}.json").write_text(json.dumps(record, separators=(",", ":")), encoding="utf-8")


def register(mobile=False):
    from cryptography.hazmat.primitives.serialization import load_der_private_key

    key = load_der_private_key(base64.b64decode(os.environ["BESTCLIENT_RELEASE_SIGNING_KEY"], validate=True), None)
    header = (CLIENT / "clientindicator/indicator_server_ca.h").read_text(encoding="utf-8")
    ca = re.search(r"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----", header, re.S)[0]
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.load_verify_locations(cadata=ca)
    batch = bytearray()
    records = []
    packages = PACKAGES + MOBILE if mobile else PACKAGES
    for package in packages:
        data = Path(f"artifacts/{package}.json").read_bytes()
        record = json.loads(data)
        if record["commit"] != os.environ["GITHUB_SHA"] or record["platform"] != package.partition("-")[0]:
            raise ValueError("Unexpected release manifest")
        signed = key.sign(data) + data
        batch.extend(len(signed).to_bytes(4, "big"))
        batch.extend(signed)
        records.append(record)

    expected = hashlib.sha256(batch).hexdigest().encode("ascii")
    for attempt in range(3):
        conn = http.client.HTTPSConnection("150.241.70.188", 8779, context=context, timeout=15)
        try:
            endpoint = "/v4/register-all" if mobile else "/v4/register-batch"
            conn.request("POST", endpoint, bytes(batch), {"Content-Type": "application/octet-stream"})
            response = conn.getresponse()
            if response.status >= 500 or response.status == 429:
                raise OSError(f"Indicator unavailable ({response.status})")
            if response.status != 200 or response.read(65) != expected:
                raise ValueError(f"Indicator rejected release ({response.status})")
            for record in records:
                print("Registered", record["platform"], record["architecture"], record["version"], record["sha256"])
            return
        except (OSError, http.client.HTTPException):
            if attempt == 2:
                raise
            time.sleep(2 ** attempt)
        finally:
            conn.close()


if __name__ == "__main__":
    mobile = os.environ.get("INCLUDE_MOBILE") == "true"
    if sys.argv[1] == "register":
        register(mobile)
    elif sys.argv[1] == "prepare":
        prepare(mobile)
    elif sys.argv[1] == "voice-header":
        voice_header()
    else:
        raise SystemExit("Expected prepare, register or voice-header")
