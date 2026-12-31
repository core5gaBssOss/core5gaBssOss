# Installation in Kubernetes

First step of [ADR-1030](../decisions/ADR-1030-one-command-installs-the-core-in-kubernetes-with-its.md), for tests. Its limits are listed there.

## What you need

- A cluster with a default storage class, `kubectl` set to it, and `helm` 3.8 or later.
- The images `5gc-<node>`, `5gc-node-config` and `5gc-postgres-chf` where the cluster can load them.
- 7.5 GB of memory and 4.2 processor cores that the pods may ask for (in the test they used under 2 GB), and three volumes of 1 GB, two of 5 GB and two of 20 GB.

## Install

```sh
scripts/helm/install.sh
```

It makes a namespace `5gc` with lab certificates, the settings store, the databases and 14 nodes, and ends when all are ready. More nodes: name them, for example `scripts/helm/install.sh smsf`. Another namespace: `NAMESPACE=...`.

With charging, analytics and lawful interception ([ADR-1031](../decisions/ADR-1031-the-databases-of-charging-and-analytics-in-kubernetes.md)):

```sh
VALUES_DIR=my-values scripts/helm/install.sh product-catalog balance-management subscriber-management provisioning chf nwdaf adrf mfaf dccf udsf li-admf li-mdf
```

Their databases come with them. The pods ask for 16 GB of memory then; the test used 6.5 GB. Each customer pays the price of the own product
only with this in `my-values/chf.yaml`:

```yaml
configOverrides:
  customer_products: {enabled: true, default_offering_ids: [], cache_seconds: 60}
```

Your images and settings:

```yaml
# my-values.yaml, for all charts: VALUES=my-values.yaml scripts/helm/install.sh
image:
  tag: v0.6.0
```

One chart: `VALUES_DIR=folder` with a file `<chart>.yaml`; `configOverrides` in it changes settings of the node.

The lab certificates are for a lab. For your own, make Secrets with the same names and keys (`scripts/helm/lab-pki-secrets.sh` lists them) and run with `SECRETS=own`.

## Update

Load the new images and run the same command. The schemas are brought up to date before the nodes.

## Look

```sh
kubectl -n 5gc get pods
kubectl -n 5gc exec postgres-chf-0 -- patronictl -c /etc/patroni.yml list
```

## Test what happens when parts fail

In a test cluster only, it deletes pods. The UDR needs its test data: `configOverrides: {test_data: true}`.

```sh
scripts/test/kubernetes.py
```

With charging installed, this makes two customers and checks holds, charges, records and bills. The CHF needs the setting above:

```sh
scripts/test/billing_checks.py kubernetes
```

## Remove

This deletes the volumes too, with all customers and records:

```sh
kubectl delete namespace 5gc
```
