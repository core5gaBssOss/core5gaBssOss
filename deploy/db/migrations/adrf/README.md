# adrf migrations after 0001

Migration 0001 of the `adrf` store is its original schema file (see `deploy/db/migrations.json`).
Every later change goes here as `NNNN-short-name.sql`, numbered above 0001, and is applied by
`scripts/db/migrate.py up --store adrf` (ADR-0762). A released migration is never edited.
