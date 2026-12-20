#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# provision.sh [HOST]: make a box ready to run velolang.org (run as root from
# the directory holding this file; tools/site_deploy.sh provision uploads it
# and runs it). Idempotent. Expects the `velo` system user and /srv/velo to
# exist already (the box's hardening). Installs certbot, curl and logrotate,
# the unit, the release, cert-hook and issue-cert commands, the access log's
# logrotate file, the ACME webroot and the directory layout, and caps the
# journal. It requests no certificate:
# velo-site-issue-cert does, once DNS points here.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
host=${1:-velolang.org}
[ "$(id -u)" = 0 ] || { echo "provision.sh: run as root" >&2; exit 1; }
id velo >/dev/null 2>&1 || { echo "provision.sh: no user velo" >&2; exit 1; }

export DEBIAN_FRONTEND=noninteractive
need=
for p in certbot curl rsync logrotate; do
    dpkg -s "$p" >/dev/null 2>&1 || need="$need $p"
done
if [ -n "$need" ]; then
    apt-get update -q
    apt-get install -y -q $need
fi

# Releases and shared state are root's; the service only reads them. The
# log directory is the one place it may write.
install -d -o root -g velo -m 0750 /srv/velo /srv/velo/releases /srv/velo/shared
install -d -o velo -g velo -m 0750 /srv/velo/logs
install -d -o root -g velo -m 0750 /srv/velo/shared/acme
install -d -o root -g velo -m 0750 /srv/velo/shared/tls

for f in velo-site-release velo-site-cert-hook velo-site-issue-cert; do
    install -o root -g root -m 0755 "$here/$f" "/usr/local/sbin/$f"
done
install -o root -g root -m 0644 "$here/velo-site.service" \
    /etc/systemd/system/velo-site.service
# The access log rotates daily, 14 kept (velo-site.logrotate).
install -o root -g root -m 0644 "$here/velo-site.logrotate" \
    /etc/logrotate.d/velo-site

conf=/etc/default/velo-site
if [ ! -e "$conf" ]; then
    printf 'SITE_HOST=%s\nSITE_TLS=\n' "$host" > "$conf"
    chmod 0644 "$conf"
fi

# A cap for the whole journal of the box (journald has no per-unit size
# limit); the site logs only its start and failures there (requests go to
# the access log).
install -d -m 0755 /etc/systemd/journald.conf.d
cat > /etc/systemd/journald.conf.d/50-velo-site.conf <<'CONF'
[Journal]
SystemMaxUse=500M
MaxRetentionSec=3month
CONF
systemctl restart systemd-journald

systemctl daemon-reload
systemctl enable velo-site.service >/dev/null
systemctl enable --now certbot.timer >/dev/null 2>&1 || true
echo "provision.sh: ready (host $host); deploy a release, then velo-site-issue-cert EMAIL once DNS resolves here"
