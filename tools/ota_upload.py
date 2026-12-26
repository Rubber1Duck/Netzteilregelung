import importlib.util
import json
import logging
import re
import sys
from pathlib import Path


def read_ota_password(path):
    source = path.read_text(encoding="utf-8")
    matches = list(re.finditer(
        r'(?m)^[ \t]*(?:'
        r'const[ \t]+char[ \t]*\*[ \t]*ota_password[ \t]*=[ \t]*'
        r'("(?:\\.|[^"\\\r\n])*")[ \t]*;|'
        r'#[ \t]*define[ \t]+ota_password[ \t]+'
        r'("(?:\\.|[^"\\\r\n])*")[ \t]*(?://[^\r\n]*)?$)',
        source,
    ))
    if len(matches) != 1:
        raise ValueError("Genau eine ota_password-Zeichenkette wird benötigt.")
    literal = matches[0].group(1) or matches[0].group(2)
    if not re.fullmatch(r'"(?:[^"\\\r\n]|\\["\\])*"', literal):
        raise ValueError("Im OTA-Passwort werden nur \\\\ und \\\" als Escapes unterstützt.")
    password = json.loads(literal)
    if not password:
        raise ValueError("Das OTA-Passwort darf nicht leer sein.")
    return password


def run_upload(uploader_path, arguments, secrets_path):
    if any(arg == "-a" or arg.startswith("-a") or arg.startswith("--auth")
           for arg in arguments):
        raise ValueError("Das OTA-Passwort darf nicht zusätzlich über Upload-Flags gesetzt werden.")

    password = read_ota_password(secrets_path)
    spec = importlib.util.spec_from_file_location("platformio_espota", uploader_path)
    if spec is None or spec.loader is None:
        raise ValueError("PlatformIO-OTA-Werkzeug konnte nicht geladen werden.")
    uploader = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(uploader)
    logging.disable(logging.DEBUG)
    return uploader.main([*arguments, "--auth", password])


if "Import" in globals():
    Import("env")
    env.Replace(
        UPLOADCMD='"$PYTHONEXE" "$PROJECT_DIR\\tools\\ota_upload.py" '
                  '"$UPLOADER" $UPLOADERFLAGS -f "$SOURCE"'
    )
elif __name__ == "__main__":
    if len(sys.argv) < 2:
        print("OTA-Upload: Pfad zum PlatformIO-OTA-Werkzeug fehlt.", file=sys.stderr)
        sys.exit(2)
    try:
        sys.exit(run_upload(
            sys.argv[1],
            sys.argv[2:],
            Path(__file__).resolve().parent.parent / "src" / "secrets.h",
        ))
    except (OSError, ValueError) as error:
        print(f"OTA-Upload: {error}", file=sys.stderr)
        sys.exit(2)
