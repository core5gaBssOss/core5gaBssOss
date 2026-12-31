-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA oam_pm;
CREATE TABLE oam_pm.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    advertised_base_url text,
    tick_interval_ms bigint NOT NULL,
    system_dn text,
    mns_root text,
    mns_version text,
    min_granularity_seconds bigint,
    file_retention_seconds bigint,
    random_seed bigint,
    max_jobs bigint,
    max_subscriptions bigint,
    measured_objects_set boolean NOT NULL DEFAULT false,
    measurements_set boolean NOT NULL DEFAULT false,
    daily_profile_set boolean NOT NULL DEFAULT false,
    scenarios_set boolean NOT NULL DEFAULT false
);
CREATE TABLE oam_pm.measured_objects (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dn text,
    ioc text,
    scale numeric,
    five_qis_set boolean NOT NULL DEFAULT false,
    snssais_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.five_qis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.measured_objects(id) ON DELETE CASCADE,
    position integer NOT NULL,
    five_qi bigint,
    factor numeric,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.snssais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.measured_objects(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    factor numeric,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.measurements (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    drb_ue_thp_dl_set boolean NOT NULL DEFAULT false,
    drb_ue_thp_dl_baseline numeric,
    drb_ue_thp_dl_noise_fraction numeric,
    drb_ue_thp_ul_set boolean NOT NULL DEFAULT false,
    drb_ue_thp_ul_baseline numeric,
    drb_ue_thp_ul_noise_fraction numeric,
    drb_air_if_delay_dl_set boolean NOT NULL DEFAULT false,
    drb_air_if_delay_dl_baseline numeric,
    drb_air_if_delay_dl_noise_fraction numeric,
    drb_air_if_delay_ul_set boolean NOT NULL DEFAULT false,
    drb_air_if_delay_ul_baseline numeric,
    drb_air_if_delay_ul_noise_fraction numeric,
    gtp_delay_ul_psa_upf_ngran_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_ul_psa_upf_ngran_mean_baseline numeric,
    gtp_delay_ul_psa_upf_ngran_mean_noise_fraction numeric,
    gtp_delay_dl_psa_upf_ngran_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_dl_psa_upf_ngran_mean_baseline numeric,
    gtp_delay_dl_psa_upf_ngran_mean_noise_fraction numeric,
    gtp_delay_dl_psa_upf_ue_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_dl_psa_upf_ue_mean_baseline numeric,
    gtp_delay_dl_psa_upf_ue_mean_noise_fraction numeric,
    gtp_delay_ul_psa_upf_ue_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_ul_psa_upf_ue_mean_baseline numeric,
    gtp_delay_ul_psa_upf_ue_mean_noise_fraction numeric,
    UNIQUE (parent_id)
);
CREATE TABLE oam_pm.daily_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.scenarios (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text,
    dn_contains text,
    start text,
    end_ text,
    multipliers_set boolean NOT NULL DEFAULT false,
    multipliers_drb_ue_thp_dl numeric,
    multipliers_drb_ue_thp_ul numeric,
    multipliers_drb_air_if_delay_dl numeric,
    multipliers_drb_air_if_delay_ul numeric,
    UNIQUE (parent_id, position)
);
