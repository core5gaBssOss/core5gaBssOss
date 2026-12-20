#include "ims_sip/endpoint.hpp"

#include <mutex>
#include <resip/stack/EventStackThread.hxx>
#include <resip/stack/SipStack.hxx>
#include <resip/stack/TransactionUser.hxx>
#include <resip/stack/Transport.hxx>
#include <resip/stack/ssl/Security.hxx>
#include <rutil/GeneralCongestionManager.hxx>
#include <rutil/Logger.hxx>
#include <stdexcept>
#include <thread>
#include <utility>

namespace ims_sip {
namespace {

// reSIProcate logs whole messages below the error level, digest responses and identities included.
void limit_stack_logging() {
    static std::once_flag once;
    std::call_once(once, [] {
        resip::Log::initialize(resip::Log::Cerr, resip::Log::Err, resip::Data("ims-sip"));
    });
}

constexpr int kPollMs = 50;

// The stack always has a certificate store, by default one that reads ~/.sipCerts. There is no TLS
// transport here, so nothing is loaded.
class NoCertificates : public resip::Security {
public:
    void preload() override {}
};

} // namespace

class Endpoint::Impl : public resip::TransactionUser {
public:
    Impl(const EndpointConfig& config, Handler handler)
        : name_(config.name), handler_(std::move(handler)),
          congestion_(resip::GeneralCongestionManager::SIZE, config.max_queued_messages),
          poll_group_(resip::FdPollGrp::create()), interruptor_(*poll_group_) {
        resip::SipStackOptions options;
        options.mSecurity = std::make_unique<NoCertificates>().release(); // the stack deletes it
        options.mAsyncProcessHandler = &interruptor_;
        options.mPollGrp = poll_group_.get();
        stack_ = std::make_unique<resip::SipStack>(options);

        const auto version = config.address.find(':') == std::string::npos ? resip::V4 : resip::V6;
        const auto listen = [&](resip::TransportType type) {
            stack_->addTransport(
                type, config.port, version, resip::StunDisabled, resip::Data(config.address));
        };
        if (!config.udp && !config.tcp) {
            throw std::runtime_error("SIP endpoint " + config.name + " has no transport");
        }
        try {
            if (config.udp) {
                listen(resip::UDP);
            }
            if (config.tcp) {
                listen(resip::TCP);
            }
        } catch (const resip::BaseException& error) {
            throw std::runtime_error("SIP endpoint " + config.name + " cannot listen on " +
                                     config.address + ":" + std::to_string(config.port) + ": " +
                                     error.getMessage().c_str());
        }
        stack_->registerTransactionUser(*this);
        stack_->setCongestionManager(&congestion_);

        stack_thread_ =
            std::make_unique<resip::EventStackThread>(*stack_, interruptor_, *poll_group_);
        stack_thread_->run();
        handler_thread_ = std::jthread([this](const std::stop_token& stop) { handle(stop); });
    }

    ~Impl() override {
        handler_thread_.request_stop();
        handler_thread_.join();
        stack_thread_->shutdown();
        stack_thread_->join();
        stack_thread_.reset();
        stack_->setCongestionManager(nullptr);
        stack_.reset();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    const resip::Data& name() const override { return name_; }

    void send(std::unique_ptr<resip::SipMessage> message) {
        stack_->send(std::move(message), this);
    }
    void send_to(std::unique_ptr<resip::SipMessage> message, const resip::Uri& next_hop) {
        stack_->sendTo(std::move(message), next_hop, this);
    }
    void cancel(const resip::Data& transaction_id) {
        stack_->cancelClientInviteTransaction(transaction_id, nullptr);
    }

private:
    void handle(const std::stop_token& stop) {
        while (!stop.stop_requested()) {
            std::unique_ptr<resip::Message> message(mFifo.getNext(kPollMs));
            auto* sip = dynamic_cast<resip::SipMessage*>(message.get());
            if (sip == nullptr) {
                continue; // nothing arrived, or an event of the stack itself
            }
            static_cast<void>(message.release());
            handler_(std::unique_ptr<resip::SipMessage>(sip));
        }
    }

    resip::Data name_;
    Handler handler_;
    resip::GeneralCongestionManager congestion_;
    std::unique_ptr<resip::FdPollGrp> poll_group_;
    resip::EventThreadInterruptor interruptor_;
    std::unique_ptr<resip::SipStack> stack_;
    std::unique_ptr<resip::EventStackThread> stack_thread_;
    std::jthread handler_thread_;
};

Endpoint::Endpoint(const EndpointConfig& config, Handler handler) {
    limit_stack_logging();
    impl_ = std::make_unique<Impl>(config, std::move(handler));
}

Endpoint::~Endpoint() = default;

void Endpoint::send(std::unique_ptr<resip::SipMessage> message) {
    impl_->send(std::move(message));
}

void Endpoint::send_to(std::unique_ptr<resip::SipMessage> message, const resip::Uri& next_hop) {
    impl_->send_to(std::move(message), next_hop);
}

void Endpoint::cancel(const resip::Data& transaction_id) {
    impl_->cancel(transaction_id);
}

} // namespace ims_sip
