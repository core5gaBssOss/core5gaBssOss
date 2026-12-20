// A PostgreSQL connection that is opened again when the server has closed it (ADR-0828).
//
// pqxx::connection never reconnects: after a PostgreSQL restart every statement on it fails until
// the process is restarted. The connection is checked before use, not after a failure: a statement
// is never sent twice, so nothing is written twice. A transaction the server cuts off half way
// still fails; the next use gets a new connection.
#pragma once

#include <spdlog/spdlog.h>

#include <memory>
#include <poll.h>
#include <pqxx/pqxx>
#include <string>
#include <utility>

namespace nf_config {

class PgConnection {
public:
    // Throws pqxx::broken_connection if the server cannot be reached.
    explicit PgConnection(std::string conninfo)
        : conninfo_(std::move(conninfo)), conn_(std::make_unique<pqxx::connection>(conninfo_)) {}

    // The connection, opened again first if the server has closed it. Throws
    // pqxx::broken_connection if it cannot be opened. One caller at a time, as for
    // pqxx::connection; no transaction may be open on it.
    pqxx::connection& live() {
        if (!conn_ || !conn_->is_open() || closed_by_server()) {
            conn_.reset();
            conn_ = std::make_unique<pqxx::connection>(conninfo_);
            spdlog::info("PostgreSQL connection opened again");
        }
        return *conn_;
    }

private:
    // Nothing is due on an idle connection: no NF uses LISTEN. Data waiting there is the server's
    // farewell ("terminating connection due to administrator command") or the end of the stream.
    bool closed_by_server() const {
        pollfd fd{.fd = conn_->sock(), .events = POLLIN, .revents = 0};
        return ::poll(&fd, 1, 0) != 0;
    }

    std::string conninfo_;
    std::unique_ptr<pqxx::connection> conn_;
};

} // namespace nf_config
