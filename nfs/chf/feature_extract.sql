-- ADR-0350: CHF CDRs -> NWDAF subscriber features, for one day.
--
-- Computed ONCE here rather than re-derived by each consumer, so a model, a revenue query and a
-- bill run cannot disagree about the same subscriber's usage.
--
-- Two correctness rules this query exists to enforce in one place:
--
--   1. USAGE is what was used, per session: the volume of an Update is a running total by default,
--      and that of a Release the whole session. How the steps follow from them, and :cumulative, are
--      explained in usage_extract.sql, which has the same expressions (ADR-0885). Before, the running
--      totals were added up, which counted a session of many Updates many times, and a session
--      without Updates not at all.
--   2. SESSION COUNT comes from DISTINCT charging_data_ref, not from row count -- one session
--      produces a Create, several Updates and a Release, and counting rows would inflate a
--      three-update session into five "sessions".
--
--   3. SPEND comes from the final rows (Release, and Event for one-time events): there it is what was
--      settled (ADR-0849); on Create and Update it is what was held.
--
-- All are mistakes a consumer writing their own SQL makes silently, and neither shows up as an
-- error: the numbers are simply wrong and plausible.
-- :part_count and :part_number: as in usage_extract.sql.
INSERT INTO chf_features.subscriber_features
WITH cdr_rows AS (
    SELECT subscriber_identifier, charging_data_ref, operation, invocation_sequence_number AS n,
           COALESCE(rating_group, -1) AS rating_group, COALESCE(used_total_volume, 0) AS used,
           recorded_date,
           MIN(invocation_sequence_number) OVER (PARTITION BY charging_data_ref) AS first_n
    FROM chf_cdr.cdr
    WHERE recorded_date >= DATE_SUB(:feature_date, INTERVAL 1 DAY)
      AND recorded_date <= :feature_date
      AND charging_information_type IN ('', 'PDUSession')
      AND MOD(ABS(MURMUR_HASH3_32(subscriber_identifier)), :part_count) = :part_number
      AND charging_data_ref IN (SELECT charging_data_ref FROM chf_cdr.cdr
                                WHERE recorded_date = :feature_date)
), steps AS (
    SELECT cdr_rows.*,
           LAG(used, 1, NULL) OVER (PARTITION BY charging_data_ref, rating_group, operation
                                    ORDER BY n) AS before_it
    FROM cdr_rows
    WHERE operation IN ('Update', 'Release')
), updates AS (
    SELECT steps.*,
           CASE WHEN operation = 'Release' OR (n = first_n AND n > 2) THEN 0
                WHEN :cumulative = 1 AND before_it IS NOT NULL AND used >= before_it
                    THEN used - before_it
                ELSE used END AS step
    FROM steps
), octets AS (
    SELECT summed.*,
           CASE WHEN operation = 'Release'
                THEN CASE WHEN first_n > 2 OR total = 0 THEN 0
                          ELSE GREATEST(total - steps, 0) * (used / total) END
                WHEN total < steps AND first_n <= 2 THEN step * (total / steps)
                ELSE step END AS used_now
    FROM (SELECT updates.*,
                 SUM(step) OVER (PARTITION BY charging_data_ref) AS steps,
                 SUM(CASE WHEN operation = 'Release' THEN used END)
                     OVER (PARTITION BY charging_data_ref) AS total
          FROM updates) summed
), sessions_of_day AS (
    SELECT subscriber_identifier, charging_data_ref, SUM(used_now) AS session_octets
    FROM octets WHERE recorded_date = :feature_date GROUP BY 1, 2
), volumes AS (
    SELECT subscriber_identifier,
           CAST(ROUND(SUM(session_octets)) AS BIGINT) AS total_used_octets,
           CAST(ROUND(MAX(session_octets)) AS BIGINT) AS max_session_octets,
           AVG(session_octets)                        AS avg_session_octets,
           STDDEV(session_octets)                     AS stddev_session_octets
    FROM sessions_of_day GROUP BY 1
)
SELECT
    :feature_date                                        AS feature_date,
    c.subscriber_identifier,
    86400                                                AS window_seconds,
    COUNT(DISTINCT charging_data_ref)                    AS session_count,
    COALESCE(MAX(v.total_used_octets), 0)                AS total_used_octets,
    COALESCE(MAX(v.max_session_octets), 0)               AS max_session_octets,
    COALESCE(MAX(v.avg_session_octets), 0)               AS avg_session_octets,
    COALESCE(MAX(v.stddev_session_octets), 0)            AS stddev_session_octets,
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
         THEN COALESCE(MAX(v.total_used_octets), 0) / SUM(COALESCE(granted_total_volume, 0))
         ELSE 0 END                                      AS grant_utilisation,
    NOW()                                                AS computed_at
FROM chf_cdr.cdr c LEFT JOIN volumes v ON v.subscriber_identifier = c.subscriber_identifier
WHERE c.recorded_date = :feature_date
  AND MOD(ABS(MURMUR_HASH3_32(c.subscriber_identifier)), :part_count) = :part_number
GROUP BY c.subscriber_identifier;
