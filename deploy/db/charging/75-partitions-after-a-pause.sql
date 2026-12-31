-- ADR-1034: pg_partman makes new daily partitions of a table only while the table gets data. After
-- seven days without a row the next one went into the DEFAULT partition, and so did all others from
-- then on, without an error. Now the partitions are made whether there is data or not.
UPDATE partman.part_config SET infinite_time_partitions = true WHERE NOT infinite_time_partitions;

-- Where it has happened, the rows move to the partitions of their days. pg_partman makes these.
DO $$
DECLARE
    v_table text;
    v_moved bigint;
BEGIN
    FOR v_table IN SELECT parent_table FROM partman.part_config LOOP
        -- pg_partman keeps its helper until the end of the transaction, with the columns of the last table.
        DROP TABLE IF EXISTS pg_temp.partman_temp_data_storage;
        LOOP
            SELECT partman.partition_data_time(v_table, p_batch_count => 100) INTO v_moved;
            EXIT WHEN v_moved = 0;
        END LOOP;
    END LOOP;
END $$;
