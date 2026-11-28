"""
Elite Dangerous (Cobra Engine OVL v19 / FREA) localization unpacker.
Locates Win64/Global/Localised/<Lang>/<Code>.ovl via SHA-1 path hashing,
decrypts the FREA container (RSA-2048 public key from EliteDangerous64.exe + AES-256-ECB),
and extracts FGDK:Text:txt strings and mainfonts.scaleformlanguagedata.
"""
import hashlib
import json
import os
import struct
import zlib
import pefile
from cryptography.hazmat.primitives.serialization import load_der_public_key
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

GAME_DIR = r"D:\Progs\Steam\steamapps\common\Elite Dangerous\Products\elite-dangerous-odyssey-64"
EXE_PATH = os.path.join(GAME_DIR, "EliteDangerous64.exe")
WIN64_DIR = os.path.join(GAME_DIR, "Win64")
OUT_ROOT = os.path.dirname(os.path.abspath(__file__))
RSA_TABLE_VA = 0x145E66030  # EliteDangerous64.exe 4.4.2.1 (2026.10.23.334925)

LANGUAGES = [
    ("english_uk",    r"\global\localised\english\uk.ovl"),
    ("russian_ru",    r"\global\localised\russian\ru.ovl"),
    ("french_fr",     r"\global\localised\french\fr.ovl"),
    ("german_de",     r"\global\localised\german\de.ovl"),
    ("spanish_es",    r"\global\localised\spanish\es.ovl"),
    ("portuguese_br", r"\global\localised\portuguese\br.ovl"),
]


def load_frea_rsa_key():
    pe = pefile.PE(EXE_PATH, fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    with open(EXE_PATH, "rb") as f:
        data = f.read()
    off = pe.get_offset_from_rva(RSA_TABLE_VA - base)
    key_len, _, key_ptr = struct.unpack_from("<IIQ", data, off)
    k_off = pe.get_offset_from_rva(key_ptr - base)
    pub = load_der_public_key(data[k_off : k_off + key_len])
    return pub.public_numbers(), pub.key_size // 8


def decrypt_frea(vpath, nums, rsa_size):
    sha1_hex = hashlib.sha1(vpath.lower().encode("ascii")).hexdigest()
    fpath = os.path.join(WIN64_DIR, "0" + sha1_hex[0], sha1_hex)
    raw = open(fpath, "rb").read()
    assert raw[:4] == b"FREA", f"Unexpected magic: {raw[:4]!r}"
    enc_blk = raw[6 : 6 + rsa_size]
    cipher_body = raw[6 + rsa_size :]

    m = pow(int.from_bytes(enc_blk, "big"), nums.e, nums.n)
    dec = m.to_bytes(rsa_size, "big")
    sep = dec.index(b"\x00", 2)
    payload = dec[sep + 1 :]
    plain_size = struct.unpack_from("<I", payload, 0)[0]

    sha1_bytes = sha1_hex.encode("ascii")
    aes_key = bytes(payload[4 + i] ^ sha1_bytes[i % len(sha1_bytes)] for i in range(32))
    dec_ctx = Cipher(algorithms.AES(aes_key), modes.ECB()).decryptor()
    pt = payload[36:] + dec_ctx.update(cipher_body) + dec_ctx.finalize()
    return sha1_hex, fpath, pt[:plain_size]


def extract_texts_from_ovl(ovl_bytes):
    assert ovl_bytes[:4] == b"FRES"
    names_len = struct.unpack_from("<I", ovl_bytes, 0x10)[0]
    num_mimes = struct.unpack_from("<H", ovl_bytes, 0x1E)[0]
    num_files = struct.unpack_from("<I", ovl_bytes, 0x20)[0]
    num_pool_groups = struct.unpack_from("<I", ovl_bytes, 0x30)[0]
    num_pools = struct.unpack_from("<I", ovl_bytes, 0x34)[0]

    names_start = 0x90
    files_off = names_start + names_len + num_mimes * 24

    hash_to_file = {}
    for i in range(num_files):
        name_off, fhash, flags_ext = struct.unpack_from("<3I", ovl_bytes, files_off + i * 12)
        end = ovl_bytes.index(b"\x00", names_start + name_off)
        fname = ovl_bytes[names_start + name_off : end].decode("ascii", errors="replace")
        hash_to_file[fhash] = (fname, flags_ext >> 16)

    spos = files_off + num_files * 12
    assert ovl_bytes[spos : spos + 6] == b"STATIC"
    ah = struct.unpack_from("<16I", ovl_bytes, spos + 0x10)
    num_frags, num_roots, comp_size, uncomp_size, pools_data_size = ah[5], ah[6], ah[9], ah[10], ah[13]
    zpos = ovl_bytes.find(b"\x78\x9c", spos + 0x40, spos + 0x80)
    dec = zlib.decompress(ovl_bytes[zpos : zpos + comp_size])
    assert len(dec) == uncomp_size

    off = num_pool_groups * 4
    pools = []
    for _ in range(num_pools):
        _, _, sz, poff, _, _, _, _ = struct.unpack_from("<8I", dec, off)
        pools.append((sz, poff))
        off += 32

    meta_end = len(dec) - pools_data_size
    roots_off = meta_end - (num_roots * 16 + num_frags * 16)
    pools_data = dec[meta_end:]

    texts = {}
    for i in range(num_roots):
        fhash, _, pool_idx, data_off = struct.unpack_from("<4I", dec, roots_off + i * 16)
        if pool_idx >= len(pools):
            continue
        info = hash_to_file.get(fhash)
        if not info or info[1] == 0:
            continue
        abs_off = pools[pool_idx][1] + data_off
        if abs_off + 4 <= len(pools_data):
            slen = struct.unpack_from("<I", pools_data, abs_off)[0]
            if abs_off + 4 + slen <= len(pools_data):
                texts[info[0]] = pools_data[abs_off + 4 : abs_off + 4 + slen].decode("utf-8", errors="replace")
    return texts


if __name__ == "__main__":
    ovl_dir = os.path.join(OUT_ROOT, "ovl")
    ext_dir = os.path.join(OUT_ROOT, "extracted")
    os.makedirs(ovl_dir, exist_ok=True)
    os.makedirs(ext_dir, exist_ok=True)

    nums, rsa_size = load_frea_rsa_key()
    for name, vpath in LANGUAGES:
        sha1_hex, _, pt = decrypt_frea(vpath, nums, rsa_size)
        with open(os.path.join(ovl_dir, f"{name}.ovl"), "wb") as f:
            f.write(pt)
        texts = extract_texts_from_ovl(pt)
        with open(os.path.join(ext_dir, f"{name}.json"), "w", encoding="utf-8") as f:
            json.dump(texts, f, ensure_ascii=False, indent=2)
        print(f"{name}: {len(texts)} strings -> extracted/{name}.json (src Win64/0{sha1_hex[0]}/{sha1_hex})")
