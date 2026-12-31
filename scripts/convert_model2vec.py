#!/usr/bin/env python3
"""
Convert a Model2Vec / Potion static embedding export into NTcode's NTE1 binary format.

NTE1 binary format (little-endian):
  Header (16 bytes):
    - magic:       "NTE1" (4 bytes)
    - version:     uint32 = 1
    - vocab_count: uint32 (1..1,000,000)
    - dims:        uint32 (1..4,096)
  Entries (sorted lexicographically by UTF-8 lowercase token bytes):
    - tok_len:     uint16 (1..1,024)
    - tok:         tok_len raw UTF-8 bytes
    - scale:       float32 (max_abs / 127.0, or 0.0 for zero vectors)
    - vec:         dims signed int8 values in [-127, 127]

Supported inputs (Python 3 stdlib only, no numpy/torch required):
  1) A directory containing `tokenizer.json` and `model.safetensors` (F32/F16/BF16), OR
  2) A JSON file mapping tokens to float vectors: `{"hello": [0.1, -0.2, ...], ...}`,
     or `{"vocab": [...], "embeddings": [[...], ...]}`.

Usage:
  python3 scripts/convert_model2vec.py --input path/to/model_dir --out model.nte1
  python3 scripts/convert_model2vec.py --input embeddings.json --out model.nte1 --dims 256
"""

import argparse
import json
import math
import os
import struct
import sys


MAGIC = b"NTE1"
VERSION = 1
MAX_VOCAB = 1_000_000
MAX_DIMS = 4096
MAX_TOK_LEN = 1024


def bf16_to_f32(raw_bytes):
    count = len(raw_bytes) // 2
    vals = []
    for (u16,) in struct.iter_unpack("<H", raw_bytes[: count * 2]):
        bits = u16 << 16
        vals.append(struct.unpack("<f", struct.pack("<I", bits))[0])
    return vals


def f16_to_f32(raw_bytes):
    count = len(raw_bytes) // 2
    return [v for (v,) in struct.iter_unpack("<e", raw_bytes[: count * 2])]


def f32_from_bytes(raw_bytes):
    count = len(raw_bytes) // 4
    return [v for (v,) in struct.iter_unpack("<f", raw_bytes[: count * 4])]


def quantize_i8(vec):
    norm_sq = sum(float(x) * float(x) for x in vec)
    norm = math.sqrt(norm_sq)
    if norm <= 1e-12:
        return 0.0, bytes(len(vec))
    inv_norm = 1.0 / norm
    normed = [float(x) * inv_norm for x in vec]
    max_abs = max(abs(x) for x in normed)
    if max_abs <= 1e-12:
        return 0.0, bytes(len(vec))
    scale = max_abs / 127.0
    q = bytearray(len(normed))
    for i, x in enumerate(normed):
        qi = int(round(x / scale))
        if qi > 127:
            qi = 127
        elif qi < -127:
            qi = -127
        q[i] = qi & 0xFF
    return float(scale), bytes(q)


def normalize_token(tok):
    # Strip common subword prefixes (WordPiece/SentencePiece/BPE markers)
    if tok.startswith("##"):
        tok = tok[2:]
    elif tok.startswith("\u2581") or tok.startswith("\u0120"):
        tok = tok[1:]
    # ASCII lowercase only to match C runtime
    out = []
    for ch in tok:
        o = ord(ch)
        if 65 <= o <= 90:
            out.append(chr(o + 32))
        else:
            out.append(ch)
    return "".join(out)


def load_safetensors(st_path):
    with open(st_path, "rb") as f:
        hdr_len_bytes = f.read(8)
        if len(hdr_len_bytes) != 8:
            raise ValueError("Truncated safetensors header length")
        (hdr_len,) = struct.unpack("<Q", hdr_len_bytes)
        if hdr_len > 64 * 1024 * 1024:
            raise ValueError("safetensors header too large")
        hdr = json.loads(f.read(hdr_len).decode("utf-8"))
        data_start = 8 + hdr_len

        # Pick the primary 2D embedding tensor
        tensor_name = None
        tensor_meta = None
        for k, v in hdr.items():
            if k == "__metadata__" or not isinstance(v, dict):
                continue
            shape = v.get("shape", [])
            if len(shape) == 2:
                tensor_name = k
                tensor_meta = v
                if "embed" in k.lower():
                    break
        if tensor_meta is None:
            raise ValueError("No 2D embedding tensor found in safetensors")

        dtype = tensor_meta["dtype"]
        rows, cols = tensor_meta["shape"]
        off_start, off_end = tensor_meta["data_offsets"]
        f.seek(data_start + off_start)
        raw = f.read(off_end - off_start)

    if dtype == "F32":
        flat = f32_from_bytes(raw)
    elif dtype == "F16":
        flat = f16_to_f32(raw)
    elif dtype == "BF16":
        flat = bf16_to_f32(raw)
    else:
        raise ValueError(f"Unsupported safetensors dtype: {dtype} (expected F32/F16/BF16)")

    if len(flat) != rows * cols:
        raise ValueError(f"Tensor {tensor_name} byte count mismatch: got {len(flat)}, expected {rows * cols}")

    matrix = [flat[r * cols : (r + 1) * cols] for r in range(rows)]
    return matrix, cols


def load_from_dir(model_dir):
    tok_path = os.path.join(model_dir, "tokenizer.json")
    st_path = os.path.join(model_dir, "model.safetensors")
    if not os.path.isfile(tok_path):
        raise ValueError(f"Missing {tok_path}")
    if not os.path.isfile(st_path):
        raise ValueError(f"Missing {st_path}")

    with open(tok_path, "r", encoding="utf-8") as f:
        tok_doc = json.load(f)

    vocab_map = tok_doc.get("model", {}).get("vocab")
    if not isinstance(vocab_map, dict):
        raise ValueError("tokenizer.json missing model.vocab object")

    matrix, dims = load_safetensors(st_path)
    items = {}
    for raw_tok, idx in vocab_map.items():
        if not isinstance(idx, int) or idx < 0 or idx >= len(matrix):
            continue
        norm = normalize_token(raw_tok)
        if not norm:
            continue
        # Keep first occurrence on lowercase collision
        if norm not in items:
            items[norm] = matrix[idx]
    return items, dims


def load_from_json(json_path):
    with open(json_path, "r", encoding="utf-8") as f:
        doc = json.load(f)

    if isinstance(doc, dict) and "vocab" in doc and "embeddings" in doc:
        vocab = doc["vocab"]
        embs = doc["embeddings"]
        if len(vocab) != len(embs):
            raise ValueError("vocab and embeddings length mismatch")
        pairs = zip(vocab, embs)
    elif isinstance(doc, dict):
        pairs = doc.items()
    else:
        raise ValueError("Unsupported JSON format")

    items = {}
    dims = None
    for raw_tok, vec in pairs:
        if not isinstance(vec, list) or not vec:
            continue
        if dims is None:
            dims = len(vec)
        elif len(vec) != dims:
            raise ValueError(f"Inconsistent vector dimension for token {raw_tok!r}")
        norm = normalize_token(str(raw_tok))
        if norm and norm not in items:
            items[norm] = vec
    if dims is None:
        raise ValueError("No valid embeddings found in JSON")
    return items, dims


def write_nte1(items, dims, out_path, max_vocab=None, target_dims=None):
    if target_dims is not None:
        if target_dims <= 0 or target_dims > dims:
            raise ValueError(f"--dims {target_dims} out of range (source dims={dims})")
        dims = target_dims

    if dims <= 0 or dims > MAX_DIMS:
        raise ValueError(f"dims={dims} out of range (1..{MAX_DIMS})")

    encoded_entries = []
    for tok, vec in items.items():
        tb = tok.encode("utf-8")
        if not tb or len(tb) > MAX_TOK_LEN:
            continue
        encoded_entries.append((tb, vec[:dims]))

    # Sort strictly by unsigned UTF-8 byte sequence (matches C runtime binary search)
    encoded_entries.sort(key=lambda pair: pair[0])

    if max_vocab is not None and max_vocab > 0:
        encoded_entries = encoded_entries[:max_vocab]

    vocab_count = len(encoded_entries)
    if vocab_count == 0 or vocab_count > MAX_VOCAB:
        raise ValueError(f"vocab_count={vocab_count} out of range (1..{MAX_VOCAB})")

    parent = os.path.dirname(os.path.abspath(out_path))
    if parent:
        os.makedirs(parent, exist_ok=True)

    with open(out_path, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<III", VERSION, vocab_count, dims))
        for tb, vec in encoded_entries:
            scale, qbytes = quantize_i8(vec)
            f.write(struct.pack("<H", len(tb)))
            f.write(tb)
            f.write(struct.pack("<f", scale))
            f.write(qbytes)

    return vocab_count, dims


def main():
    ap = argparse.ArgumentParser(description="Convert Model2Vec export or JSON embeddings to NTE1 format.")
    ap.add_argument("--input", required=True, help="Model directory (tokenizer.json + model.safetensors) or JSON file")
    ap.add_argument("--out", required=True, help="Output .nte1/.bin file path")
    ap.add_argument("--dims", type=int, default=None, help="Optional Matryoshka truncation dimension")
    ap.add_argument("--max-vocab", type=int, default=None, help="Optional vocabulary cap")
    args = ap.parse_args()

    if os.path.isdir(args.input):
        items, dims = load_from_dir(args.input)
    elif os.path.isfile(args.input):
        items, dims = load_from_json(args.input)
    else:
        print(f"error: input path not found: {args.input}", file=sys.stderr)
        return 1

    count, final_dims = write_nte1(items, dims, args.out, max_vocab=args.max_vocab, target_dims=args.dims)
    size_bytes = os.path.getsize(args.out)
    print(f"wrote {args.out}: vocab={count}, dims={final_dims}, bytes={size_bytes}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
