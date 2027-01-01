-- ADR-1068: the operator console shows the tables, sizes, sessions and settings of the databases. Its login may come into
-- each database and read the figures of the server; it gets no right on any table. Repeatable.
GRANT pg_read_all_settings, pg_read_all_stats TO oam_gui_bff;
DO $$
DECLARE
    d text;
BEGIN
    FOR d IN SELECT datname FROM pg_database WHERE datname IN ('charging', 'orchestration', 'udr', 'adrf', 'smsc', 'mmsc') LOOP
        EXECUTE format('GRANT CONNECT ON DATABASE %I TO oam_gui_bff', d);
    END LOOP;
END $$;
