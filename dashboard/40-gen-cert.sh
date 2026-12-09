#!/bin/sh
# Membuat sertifikat self-signed kalau belum ada di /certs.
# Untuk sertifikat sendiri (mis. mkcert), taruh cert.pem dan key.pem di folder certs/.
set -e
mkdir -p /certs
if [ -f /certs/cert.pem ] && [ -f /certs/key.pem ]; then
  echo "[cert] memakai sertifikat yang sudah ada di /certs"
  exit 0
fi
SAN="DNS:localhost,IP:127.0.0.1"
for ip in $(echo "${CERT_IPS:-}" | tr ',' ' '); do SAN="$SAN,IP:$ip"; done
for h in $(echo "${CERT_HOSTS:-}" | tr ',' ' '); do SAN="$SAN,DNS:$h"; done
echo "[cert] membuat self-signed untuk: $SAN"
openssl req -x509 -newkey rsa:2048 -nodes -days 825 \
  -keyout /certs/key.pem -out /certs/cert.pem \
  -subj "/CN=lf-dashboard" -addext "subjectAltName=$SAN" 2>/dev/null
