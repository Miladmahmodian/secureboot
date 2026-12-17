"""Ed25519 signing using the cryptography library.

API-compatible replacement for the original pure-Python implementation.
"""

from cryptography.hazmat.primitives.asymmetric.ed25519 import (
    Ed25519PrivateKey,
)
from cryptography.hazmat.primitives import serialization

Q = 2**252 + 27742317777372353535851937790883648493

def _private_key(seed):
    if len(seed) != 32:
        raise ValueError("seed must be 32 bytes")

    return Ed25519PrivateKey.from_private_bytes(seed)


def public_key(seed):
    """Derive a 32-byte Ed25519 public key from a 32-byte seed."""
    return _private_key(seed).public_key().public_bytes(
        encoding=serialization.Encoding.Raw,
        format=serialization.PublicFormat.Raw,
    )


def sign(seed, msg):
    """Sign a message using Ed25519. Returns a 64-byte signature."""
    return _private_key(seed).sign(msg)