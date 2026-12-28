-- ADR-0885: CHF CDRs -> what each subscriber used per data network in windows of :window_seconds,
-- from :from_time on. The NWDAF runs it (nfs/nwdaf/src/feature_store.cpp).
--
-- What a row's volume means:
--   * Update, :cumulative = 1 (SMF usage_reporting_mode "cumulative", the default): a running total
--     of its rating group. What was used since the row before is the difference. A total that went
--     down belongs to a new counter (a flow was replaced) and is all new.
--   * Update, :cumulative = 0 ("since_last_report"): what was used since the row before.
--   * Release: the whole session (ADR-0853), one row for each rating group (ADR-0949) or, in older
--     records, one for all. What the Updates did not have yet is its last part.
-- Two counters of one rating group that run at the same time cannot be told apart in the records and
-- count too much (up to a tenth in our tests). When the session has its Release, that total is right,
-- and the steps are scaled to it.
-- A session of which the scan has only the end (its rows start before the day before :from_time)
-- has no known total at its first row: that row counts nothing, and neither does its Release.
--
-- Subscribers can be done in :part_count parts, each with its own :part_number from 0 on, so that a
-- large network does not need more memory than Doris has.
INSERT INTO chf_features.subscriber_usage
WITH cdr_rows AS (
    SELECT subscriber_identifier, charging_data_ref, operation, invocation_sequence_number AS n,
           COALESCE(rating_group, -1) AS rating_group, COALESCE(used_total_volume, 0) AS used,
           recorded_at,
           COALESCE(get_json_string(service_charging_information,
                                    '$.PDUSession.pduSessionInformation.dnnId'), '') AS dnn,
           MIN(invocation_sequence_number) OVER (PARTITION BY charging_data_ref) AS first_n
    FROM chf_cdr.cdr
    WHERE recorded_date >= DATE_SUB(DATE(:from_time), INTERVAL 1 DAY)
      AND charging_information_type IN ('', 'PDUSession')
      AND MOD(ABS(MURMUR_HASH3_32(subscriber_identifier)), :part_count) = :part_number
      AND charging_data_ref IN (SELECT charging_data_ref FROM chf_cdr.cdr
                                WHERE recorded_date >= DATE(:from_time)
                                  AND recorded_at >= :from_time)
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
)
SELECT FROM_UNIXTIME(FLOOR(UNIX_TIMESTAMP(recorded_at) / :window_seconds) * :window_seconds)
                                    AS window_start,
       subscriber_identifier,
       dnn,
       :window_seconds              AS window_seconds,
       CAST(ROUND(SUM(used_now)) AS BIGINT) AS used_octets,
       COUNT(DISTINCT charging_data_ref) AS session_count,
       NOW()                        AS computed_at
FROM octets
WHERE recorded_at >= :from_time
GROUP BY 1, 2, 3;
