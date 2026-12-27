#pragma once

// The messages of the MMSC, in PostgreSQL (schema.sql). A message is there before the CHF is asked
// and can be fetched only once the CHF agreed.

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>

#include "charging.hpp"
#include "nf_config/pg_pool.hpp"

namespace mmsc {

enum class RecipientState { Waiting, Paid, Retrieved };

struct Stored {
    Message message;
    bool accepted = false;
};

class Store {
public:
    explicit Store(nf_config::PgPool& pool) : pool_(pool) {}

    void ensure_schema();

    // False: this submission is there already, `earlier` has it.
    bool add(const Message& message, const std::string& submission_hash, Stored* earlier);
    void accept(const std::string& id);
    void remove(const std::string& id);

    // The message when it is accepted, not expired and `supi` is one of its recipients.
    std::optional<std::pair<Message, RecipientState>> find(const std::string& id,
                                                           const std::string& supi);
    void set_state(const std::string& id, const std::string& supi, RecipientState state);

    // Removes expired messages, and those the CHF was never heard about for `asking`.
    std::size_t purge(std::chrono::seconds asking);

private:
    nf_config::PgPool& pool_;
};

} // namespace mmsc
