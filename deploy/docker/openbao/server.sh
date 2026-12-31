#!/bin/sh
# ADR-1025: one of the three OpenBao servers. They copy everything to each other (Raft), so one can
# fail. Each opens its storage by itself with the seal key; a server without it cannot read anything.
set -eu
cat > /tmp/openbao.hcl << HCL
storage "raft" {
  path = "/state/openbao"
  node_id = "$(hostname)"
$(for server in openbao-1 openbao-2 openbao-3; do
    [ "$server" = "$(hostname)" ] || cat << JOIN
  retry_join {
    leader_api_addr = "https://$server:8200"
    leader_ca_cert_file = "/build/certs/ca/ca.crt"
    leader_client_cert_file = "/build/certs/openbao/cert.pem"
    leader_client_key_file = "/build/certs/openbao/key.pem"
  }
JOIN
done)
}
listener "tcp" {
  address = "0.0.0.0:8200"
  tls_cert_file = "/build/certs/openbao/cert.pem"
  tls_key_file = "/build/certs/openbao/key.pem"
  tls_client_ca_file = "/build/certs/ca/ca.crt"
  tls_min_version = "tls13"
}
seal "static" {
  current_key_id = "1"
  current_key = "file:///build/certs/openbao/seal.key"
}
api_addr = "https://$(hostname):8200"
cluster_addr = "https://$(hostname):8201"
HCL
exec bao server -config=/tmp/openbao.hcl
