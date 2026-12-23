"""Create a local CA (once) and a server certificate for the LAN IP in secrets.ini [server] lan_ip.

Output: <secrets dir>/tls/ : ca.crt (public, goes into the Android build), ca.key, server.crt, server.key.
The CA is kept when the LAN IP changes, so the Android app does not need a new build for that.
"""
from __future__ import annotations

import configparser
import datetime as dt
import ipaddress
import os
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

DAY = dt.timedelta(days=1)


def _save_key(path: Path, key: ec.EllipticCurvePrivateKey) -> None:
    path.write_bytes(key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))


def _builder(subject: str, issuer: x509.Name | None, public_key: ec.EllipticCurvePublicKey, days: int) -> x509.CertificateBuilder:
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, subject)])
    now = dt.datetime.now(dt.UTC)
    return (x509.CertificateBuilder().subject_name(name).issuer_name(issuer or name).public_key(public_key)
            .serial_number(x509.random_serial_number()).not_valid_before(now - DAY).not_valid_after(now + days * DAY)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(public_key), critical=False))


def _usage(ca: bool) -> x509.KeyUsage:
    return x509.KeyUsage(digital_signature=not ca, key_cert_sign=ca, crl_sign=ca, content_commitment=False,
                         key_encipherment=False, data_encipherment=False, key_agreement=False,
                         encipher_only=False, decipher_only=False)


def ensure(secrets_dir: Path) -> list[str]:
    """Create what is missing or out of date. Returns the names of the new files."""
    ini = configparser.ConfigParser(interpolation=None)
    ini.read(secrets_dir / "secrets.ini", encoding="utf-8-sig")
    lan_ip = ini.get("server", "lan_ip", fallback="").strip()
    ips = {ipaddress.ip_address("127.0.0.1")} | ({ipaddress.ip_address(lan_ip)} if lan_ip else set())
    tls = secrets_dir / "tls"
    tls.mkdir(parents=True, exist_ok=True)
    made = []

    if not (tls / "ca.key").exists() or not (tls / "ca.crt").exists():
        ca_key = ec.generate_private_key(ec.SECP256R1())
        ca = (_builder("BCA182 P1 local CA", None, ca_key.public_key(), 1825)
              .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
              .add_extension(_usage(ca=True), critical=True).sign(ca_key, hashes.SHA256()))
        _save_key(tls / "ca.key", ca_key)
        (tls / "ca.crt").write_bytes(ca.public_bytes(serialization.Encoding.PEM))
        (tls / "server.crt").unlink(missing_ok=True)
        made.append("ca.crt")
    ca = x509.load_pem_x509_certificate((tls / "ca.crt").read_bytes())
    ca_key = serialization.load_pem_private_key((tls / "ca.key").read_bytes(), None)

    if (tls / "server.crt").exists() and (tls / "server.key").exists():
        old = x509.load_pem_x509_certificate((tls / "server.crt").read_bytes())
        san = old.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
        fresh = old.not_valid_after_utc - dt.datetime.now(dt.UTC) > 14 * DAY
        if fresh and set(san.get_values_for_type(x509.IPAddress)) == ips:
            return made
    key = ec.generate_private_key(ec.SECP256R1())
    names = [x509.DNSName("localhost"), *(x509.IPAddress(ip) for ip in sorted(ips, key=str))]
    cert = (_builder("bca182-p1-server", ca.subject, key.public_key(), 365)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
            .add_extension(_usage(ca=False), critical=True)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
            .add_extension(x509.SubjectAlternativeName(names), critical=False)
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(ca_key.public_key()), critical=False)
            .sign(ca_key, hashes.SHA256()))
    _save_key(tls / "server.key", key)
    (tls / "server.crt").write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    return [*made, "server.crt"]


if __name__ == "__main__":
    directory = Path(os.environ.get("BCA182_SECRETS_DIR", str(Path.home() / "bca182-secrets")))
    print(f"{directory / 'tls'}: new files: {', '.join(ensure(directory)) or 'none, all up to date'}")
