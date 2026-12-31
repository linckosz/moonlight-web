#!/bin/sh
# Render the Caddyfile from env, then run Caddy. User cert files take priority
# over automatic Let's Encrypt.
#
#   MW_DOMAIN          parent domain of every host the stack serves    [required]
#   MW_TLS_CERT        path to a user TLS cert (PEM, fullchain)        [optional]
#   MW_TLS_KEY         path to the matching private key (PEM)          [optional]
#   MW_TLS_EMAIL       ACME account email for Let's Encrypt            [optional]
#   MW_TLS_INTERNAL    1 = Caddy's internal CA, for a lab domain that no
#                      public CA certifies (never on a public box)     [optional]
#   MW_CADDYFILE_TMPL  template to render (default: the production one;
#                      docker-compose.dev.yml points it at
#                      /etc/caddy/Caddyfile.dev.tmpl)                  [optional]
set -eu

: "${MW_DOMAIN:?MW_DOMAIN is required (parent domain, e.g. example.top)}"
TEMPLATE="${MW_CADDYFILE_TMPL:-/etc/caddy/Caddyfile.tmpl}"

# TLS for the API host: user cert wins, else ACME (email if provided).
TLS_LINE=""
# TLS for the apex/www site: never the (api-only) user cert — just ACME so the
# presentation domain always obtains its own valid certificate.
SITE_TLS_LINE=""
if [ -n "${MW_TLS_CERT:-}" ] && [ -n "${MW_TLS_KEY:-}" ]; then
    echo "[mw-caddy] API TLS: using user-supplied cert ($MW_TLS_CERT)"
    TLS_LINE="tls ${MW_TLS_CERT} ${MW_TLS_KEY}"
fi
if [ -n "${MW_TLS_EMAIL:-}" ]; then
    echo "[mw-caddy] TLS: automatic Let's Encrypt (account: $MW_TLS_EMAIL)"
    [ -z "$TLS_LINE" ] && TLS_LINE="tls ${MW_TLS_EMAIL}"
    SITE_TLS_LINE="tls ${MW_TLS_EMAIL}"
else
    echo "[mw-caddy] TLS: automatic Let's Encrypt (no account email)"
fi
# Lab only: a domain no public CA will ever certify (mw.local on the mw-dns
# bench) is served under Caddy's own internal CA instead, so the whole stack —
# stream., stream.dev., the rendez-vous — can be rehearsed off the Internet.
# Never on a public box: browsers and the app reject that CA.
if [ "${MW_TLS_INTERNAL:-}" = "1" ]; then
    echo "[mw-caddy] TLS: Caddy internal CA (MW_TLS_INTERNAL=1 — lab only)"
    TLS_LINE="tls internal"
    SITE_TLS_LINE="tls internal"
fi

sed -e "s|@MW_DOMAIN@|${MW_DOMAIN}|g" \
    -e "s|@TLS_LINE@|${TLS_LINE}|g" \
    -e "s|@SITE_TLS_LINE@|${SITE_TLS_LINE}|g" \
    "$TEMPLATE" > /etc/caddy/Caddyfile

# Extra sites, optional: the *.caddy files of /etc/caddy/extra, a host folder
# outside the checkout (docker-compose.yml). They go after the stack's own
# sites, and only when Caddy accepts the whole: a mistake in one of them must
# not keep the stack from starting. Without a file there, nothing here runs.
if ls /etc/caddy/extra/*.caddy >/dev/null 2>&1; then
    { cat /etc/caddy/Caddyfile; printf '\nimport /etc/caddy/extra/*.caddy\n'; } > /etc/caddy/Caddyfile.extra
    if timeout 30 caddy validate --config /etc/caddy/Caddyfile.extra --adapter caddyfile >/tmp/extra-check.log 2>&1; then
        mv /etc/caddy/Caddyfile.extra /etc/caddy/Caddyfile
        echo "[mw-caddy] Extra sites: loaded"
    else
        echo "[mw-caddy] WARNING: extra sites LEFT OUT, Caddy refuses them:"
        tail -n 5 /tmp/extra-check.log
    fi
fi

echo "[mw-caddy] Starting Caddy ($TEMPLATE)"
exec caddy run --config /etc/caddy/Caddyfile --adapter caddyfile
