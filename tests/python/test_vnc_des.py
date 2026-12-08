"""Checks the DES tables in src/des.cpp and mirrors its VNC challenge-response in Python.

This does not run the C++ code: it reads the permutation and S-box tables out of
src/des.cpp, runs the same algorithm in Python and checks it against published DES
test vectors. The C++ test binary (tests/tests.pro) checks the C++ code itself against
the same VNC vectors.
"""

import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE = (ROOT / "src" / "des.cpp").read_text()


def table(name):
    match = re.search(r"const uint8_t %s(?:\[\d+\])+ = \{(.*?)\};" % name, SOURCE, re.S)
    if not match:
        raise AssertionError("table %s not found in src/des.cpp" % name)
    return [int(v) for v in re.findall(r"\d+", match.group(1))]


IP, FP, E, P = table("IP"), table("FP"), table("E"), table("P")
PC1, PC2, SHIFTS = table("PC1"), table("PC2"), table("SHIFTS")
S = table("S")


def permute(value, tab, in_bits):
    out = 0
    for pos in tab:
        out = (out << 1) | ((value >> (in_bits - pos)) & 1)
    return out


def feistel(r, subkey):
    x = permute(r, E, 32) ^ subkey
    out = 0
    for i in range(8):
        b = (x >> (42 - 6 * i)) & 0x3F
        row = ((b >> 4) & 2) | (b & 1)
        col = (b >> 1) & 0xF
        out = (out << 4) | S[i * 64 + row * 16 + col]
    return permute(out, P, 32)


def des_encrypt_block(block, key):
    cd = permute(key, PC1, 64)
    c, d = (cd >> 28) & 0xFFFFFFF, cd & 0xFFFFFFF
    subkeys = []
    for shift in SHIFTS:
        for _ in range(shift):
            c = ((c << 1) | (c >> 27)) & 0xFFFFFFF
            d = ((d << 1) | (d >> 27)) & 0xFFFFFFF
        subkeys.append(permute((c << 28) | d, PC2, 56))
    ip = permute(block, IP, 64)
    left, right = ip >> 32, ip & 0xFFFFFFFF
    for k in subkeys:
        left, right = right, left ^ feistel(right, k)
    return permute((right << 32) | left, FP, 64)


def mirror(byte):
    return int("{:08b}".format(byte)[::-1], 2)


def vnc_response(challenge, password):
    """VNC auth: DES-encrypt the 16-byte challenge with the bit-mirrored password bytes."""
    key_bytes = (password.encode("latin-1") + b"\0" * 8)[:8]
    key = int.from_bytes(bytes(mirror(b) for b in key_bytes), "big")
    out = b""
    for half in (challenge[:8], challenge[8:]):
        out += des_encrypt_block(int.from_bytes(half, "big"), key).to_bytes(8, "big")
    return out


# Same vectors as tests/tst_vnc_viewer.cpp. Dummy test passwords, not real credentials.
VNC_VECTORS = [
    (bytes(range(16)), "test", "51a89fa0013d72c655019513af52c20c"),
]


class DesTables(unittest.TestCase):
    def test_table_sizes(self):
        self.assertEqual([len(IP), len(FP), len(E), len(P)], [64, 64, 48, 32])
        self.assertEqual([len(PC1), len(PC2), len(SHIFTS), len(S)], [56, 48, 16, 512])
        self.assertEqual(sum(SHIFTS), 28)

    def test_permutations_are_bijections(self):
        self.assertEqual(sorted(IP), list(range(1, 65)))
        self.assertEqual(sorted(FP), list(range(1, 65)))
        self.assertEqual(sorted(P), list(range(1, 33)))
        for i, pos in enumerate(IP):  # FP is the inverse of IP
            self.assertEqual(FP[pos - 1], i + 1)

    def test_sbox_rows_are_permutations(self):
        for row in range(32):
            self.assertEqual(sorted(S[row * 16:(row + 1) * 16]), list(range(16)))


class DesVectors(unittest.TestCase):
    def test_published_vectors(self):
        vectors = [
            # (key, plaintext, ciphertext): the worked FIPS 46 example and a classic weak-ish case
            (0x133457799BBCDFF1, 0x0123456789ABCDEF, 0x85E813540F0AB405),
            (0x0E329232EA6D0D73, 0x8787878787878787, 0x0000000000000000),
            (0x0123456789ABCDEF, 0x4E6F772069732074, 0x3FA40E8A984D4815),
        ]
        for key, plain, cipher in vectors:
            self.assertEqual(des_encrypt_block(plain, key), cipher, hex(key))


class VncChallenge(unittest.TestCase):
    def test_known_responses(self):
        for challenge, password, expected in VNC_VECTORS:
            self.assertEqual(vnc_response(challenge, password).hex(), expected)

    def test_only_first_eight_password_bytes_count(self):
        challenge = bytes(range(16, 32))
        self.assertEqual(vnc_response(challenge, "abcdefgh"), vnc_response(challenge, "abcdefghijk"))
        self.assertNotEqual(vnc_response(challenge, "abcdefgh"), vnc_response(challenge, "abcdefgi"))

    def test_key_bytes_are_bit_mirrored(self):
        self.assertEqual(mirror(0x01), 0x80)
        self.assertEqual(mirror(0x74), 0x2E)  # 't'


if __name__ == "__main__":
    unittest.main()
