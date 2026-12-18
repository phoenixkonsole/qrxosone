#!/usr/bin/env python3
"""A test CA and a certificate for discord.com, gateway.discord.gg and cdn.discordapp.com.

Writes ca.pem, server.pem (certificate + key) and <hash>.0 (the CA for AmiSSL:Certs) into argv[1].
Both are valid from 1970-01-01: a guest without a battery clock (date 1978 or 2000) and a guest
whose clock is a little behind the host accept them all the same (AmiSSL checks notBefore).
They end in 2037: programs with a 32-bit time_t of their own (bebboget's TLS) cannot read a later
date and refuse the certificate.
"""
import datetime, os, subprocess, sys
from cryptography import x509
from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa

d = sys.argv[1] if len(sys.argv) > 1 else "."
os.makedirs(d, exist_ok=True)
start = datetime.datetime(1970, 1, 1, tzinfo=datetime.timezone.utc)
end = datetime.datetime(2037, 12, 31, tzinfo=datetime.timezone.utc)

def key():
    return rsa.generate_private_key(public_exponent=65537, key_size=2048)

ca_key = key()
ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "QRX Test CA")])
ca = (x509.CertificateBuilder().subject_name(ca_name).issuer_name(ca_name)
      .public_key(ca_key.public_key()).serial_number(x509.random_serial_number())
      .not_valid_before(start).not_valid_after(end)
      .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
      .add_extension(x509.KeyUsage(False, False, False, False, False, True, True, False, False), critical=True)
      .add_extension(x509.SubjectKeyIdentifier.from_public_key(ca_key.public_key()), critical=False)
      .sign(ca_key, hashes.SHA256()))

srv_key = key()
names = ["discord.com", "gateway.discord.gg", "cdn.discordapp.com", "media.discordapp.net", "www.discord.com"]
srv = (x509.CertificateBuilder()
       .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "discord.com")]))
       .issuer_name(ca_name).public_key(srv_key.public_key()).serial_number(x509.random_serial_number())
       .not_valid_before(start).not_valid_after(end)
       .add_extension(x509.SubjectAlternativeName([x509.DNSName(n) for n in names]), critical=False)
       .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
       .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(ca_key.public_key()), critical=False)
       .sign(ca_key, hashes.SHA256()))

pem = serialization.Encoding.PEM
ca_pem = ca.public_bytes(pem)
open(os.path.join(d, "ca.pem"), "wb").write(ca_pem)
open(os.path.join(d, "server.pem"), "wb").write(
    srv.public_bytes(pem) + srv_key.private_bytes(pem, serialization.PrivateFormat.TraditionalOpenSSL,
                                                  serialization.NoEncryption()))
h = subprocess.run(["openssl", "x509", "-hash", "-noout", "-in", os.path.join(d, "ca.pem")],
                   capture_output=True, text=True, check=True).stdout.strip()
open(os.path.join(d, h + ".0"), "wb").write(ca_pem)
print(h + ".0")
