#!/usr/bin/env bash
set -euo pipefail

peers="${1:?usage: $0 PEERS_FILE}"
while read -r rank endpoint; do
  [[ -z "${rank:-}" || "${rank:0:1}" == "#" ]] && continue
  host="${endpoint%:*}"
  port="${endpoint##*:}"
  echo "checking PE $rank at $host:$port"
  if command -v nc >/dev/null 2>&1; then
    nc -z -w 2 "$host" "$port" || echo "  not listening yet (okay before startup)"
  else
    echo "  nc is not installed; skipping port check"
  fi
done < "$peers"

