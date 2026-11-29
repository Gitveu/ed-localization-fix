"""
Validates ed_loc_patch.json and ed_raw_patch.json for compatibility with
xinput9_1_0.cpp's lightweight JSON parser and fixed-size stack buffers.
"""
import json
import os
import sys

HOOK_DIR = os.path.dirname(os.path.abspath(__file__))
INVISIBLE_CHARS = {
    "\u200b", "\u200c", "\u200d", "\u2060", "\ufeff",
}


def load_strict_pairs(path):
    raw = open(path, "rb").read()
    if raw.startswith(b"\xef\xbb\xbf"):
        raise ValueError("UTF-8 BOM detected; save without BOM")
    text = raw.decode("utf-8")
    pairs = []

    def hook(items):
        pairs.extend(items)
        return dict(items)

    obj = json.loads(text, object_pairs_hook=hook)
    if not isinstance(obj, dict):
        raise ValueError("Top-level JSON value must be an object")
    return pairs


def validate_file(filename, *, case_insensitive_keys, max_key_bytes, max_val_bytes, forbid_txt_suffix=False):
    path = os.path.join(HOOK_DIR, filename)
    errors = []
    warnings = []
    if not os.path.isfile(path):
        errors.append(f"{filename}: file not found")
        return errors, warnings, 0

    try:
        pairs = load_strict_pairs(path)
    except Exception as e:
        errors.append(f"{filename}: invalid JSON/UTF-8: {e}")
        return errors, warnings, 0

    seen_exact = set()
    seen_lower = set()
    for k, v in pairs:
        if not isinstance(k, str) or not isinstance(v, str):
            errors.append(f"{filename}: non-string entry for key {k!r}")
            continue
        if not k:
            errors.append(f"{filename}: empty key")
            continue
        if not v:
            warnings.append(f"{filename}: empty value for key {k!r}")

        if k in seen_exact:
            errors.append(f"{filename}: duplicate key {k!r}")
        seen_exact.add(k)

        kl = k.lower()
        if case_insensitive_keys and kl in seen_lower:
            errors.append(f"{filename}: case-insensitive duplicate key {k!r}")
        seen_lower.add(kl)

        if forbid_txt_suffix and kl.endswith(":txt"):
            errors.append(f"{filename}: key {k!r} must not include ':txt' suffix")

        kb = len(k.encode("utf-8"))
        vb = len(v.encode("utf-8"))
        if kb >= max_key_bytes:
            errors.append(f"{filename}: key {k!r} is {kb} bytes (limit < {max_key_bytes})")
        if vb >= max_val_bytes:
            errors.append(f"{filename}: value for {k!r} is {vb} bytes (limit < {max_val_bytes})")

        for label, s in (("key", k), ("value", v)):
            for ch in s:
                if ch in INVISIBLE_CHARS:
                    errors.append(f"{filename}: invisible char U+{ord(ch):04X} in {label} of {k!r}")
                elif ord(ch) < 0x20 and ch not in ("\n", "\r", "\t"):
                    errors.append(f"{filename}: control char 0x{ord(ch):02X} in {label} of {k!r}")

    return errors, warnings, len(pairs)


def main():
    all_errors = []
    all_warnings = []

    e, w, n_loc = validate_file(
        "ed_loc_patch.json",
        case_insensitive_keys=True,
        max_key_bytes=512,
        max_val_bytes=8192,
        forbid_txt_suffix=True,
    )
    all_errors.extend(e)
    all_warnings.extend(w)

    e, w, n_raw = validate_file(
        "ed_raw_patch.json",
        case_insensitive_keys=False,
        max_key_bytes=512,
        max_val_bytes=480,
    )
    all_errors.extend(e)
    all_warnings.extend(w)

    for msg in all_warnings:
        print(f"[WARN] {msg}")
    for msg in all_errors:
        print(f"[ERR]  {msg}")

    if all_errors:
        print(f"\nValidation FAILED ({len(all_errors)} error(s)).")
        sys.exit(1)

    print(f"Validation OK: ed_loc_patch.json ({n_loc} keys), ed_raw_patch.json ({n_raw} keys).")


if __name__ == "__main__":
    main()
