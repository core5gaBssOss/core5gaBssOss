-- ADR-0350: CHF CDRs -> NWDAF subscriber features, for one day.
--
-- Computed ONCE here rather than re-derived by each consumer, so a model, a revenue query and a
-- bill run cannot disagree about the same subscriber's usage.
--
-- Two correctness rules this query exists to enforce in one place:
--
--   1. USAGE comes from the Updates, not from the Release records: since ADR-0853 a Release CDR
--      carries the whole session's volume, so summing all operations would count it twice.
--   2. SESSION COUNT comes from DISTINCT charging_data_ref, not from row count -- one session
--      produces a Create, several Updates and a Release, and counting rows would inflate a
--      three-update session into five "sessions".
--
--   3. SPEND comes from the final rows (Release, and Event for one-time events): there it is what was
--      settled (ADR-0849); on Create and Update it is what was held.
--
-- All are mistakes a consumer writing their own SQL makes silently, and neither shows up as an
-- error: the numbers are simply wrong and plausible.
INSERT INTO chf_features.subscriber_features
SELECT
    :feature_date                                        AS feature_date,
    subscriber_identifier,
    86400                                                AS window_seconds,
    COUNT(DISTINCT charging_data_ref)                    AS session_count,
    SUM(CASE WHEN operation = 'Release' THEN 0 ELSE COALESCE(used_total_volume, 0) END)                  AS total_used_octets,
    MAX(CASE WHEN operation = 'Release' THEN 0 ELSE COALESCE(used_total_volume, 0) END)                  AS max_session_octets,
    AVG(CASE WHEN operation = 'Release' THEN 0 ELSE COALESCE(used_total_volume, 0) END)                  AS avg_session_octets,
    STDDEV(CASE WHEN operation = 'Release' THEN 0 ELSE COALESCE(used_total_volume, 0) END)               AS stddev_session_octets,
    SUM(CASE WHEN operation IN ('Release', 'Event') THEN COALESCE(reserved_cost, 0) ELSE 0 END) AS total_spend,
    MAX(COALESCE(reserved_cost_currency, ''))            AS spend_currency,
    SUM(CASE WHEN charging_information_type = 'PDUSession' THEN 1 ELSE 0 END) AS pdu_session_cdrs,
    SUM(CASE WHEN charging_information_type = 'SMS'  THEN 1 ELSE 0 END)       AS sms_cdrs,
    SUM(CASE WHEN charging_information_type = 'MMS'  THEN 1 ELSE 0 END)       AS mms_cdrs,
    SUM(CASE WHEN charging_information_type IN ('MMTel','IMS') THEN 1 ELSE 0 END) AS voice_cdrs,
    -- Content classes are distinct rating groups (ADR-0342), which is how 5G binds a service data
    -- flow to a charge; they carry no separate charging-information block.
    SUM(CASE WHEN rating_group IN (8, 9, 10) THEN 1 ELSE 0 END)              AS content_cdrs,
    COUNT(DISTINCT rating_group)                         AS distinct_rating_groups,
    SUM(CASE WHEN is_roaming THEN 1 ELSE 0 END)          AS roaming_cdrs,
    COUNT(DISTINCT serving_plmn)                         AS distinct_serving_plmns,
    SUM(COALESCE(granted_total_volume, 0))               AS total_granted_octets,
    CASE WHEN SUM(COALESCE(granted_total_volume, 0)) > 0
         THEN SUM(CASE WHEN operation = 'Release' THEN 0 ELSE COALESCE(used_total_volume, 0) END) / SUM(COALESCE(granted_total_volume, 0))
         ELSE 0 END                                      AS grant_utilisation,
    NOW()                                                AS computed_at
FROM chf_cdr.cdr
WHERE recorded_date = :feature_date
GROUP BY subscriber_identifier;
