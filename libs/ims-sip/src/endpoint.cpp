#include "ims_sip/endpoint.hpp"

#include <map>
#include <mutex>
#include <resip/stack/EventStackThread.hxx>
#include <resip/stack/SipStack.hxx>
#include <resip/stack/TcpTransport.hxx>
#include <resip/stack/TransactionUser.hxx>
#include <resip/stack/Transport.hxx>
#include <resip/stack/UdpTransport.hxx>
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

// The protected server port over UDP. The stack answers a request through the transport named in
// the source of that request, so naming a client port's transport there moves the answer.
class ProtectedServerTransport : public resip::UdpTransport {
public:
    ProtectedServerTransport(resip::Fifo<resip::TransactionMessage>& fifo,
                             const ProtectedPorts& ports,
                             resip::IpVersion version,
                             const resip::Data& address,
                             std::map<std::uint16_t, resip::Transport*> client_transports)
        : UdpTransport(fifo, ports.server, version, resip::StunDisabled, address),
          client_for_(ports.client_for), client_towards_(ports.client_towards),
          client_transports_(std::move(client_transports)) {}

protected:
    void pushRxMsgUp(resip::SipMessage* message) override {
        std::unique_ptr<resip::SipMessage> owned(message);
        if (owned->isRequest()) {
            const auto source = source_of(*owned);
            const auto port = client_for_(source.ip, source.port);
            const auto transport = port ? client_transports_.find(*port) : client_transports_.end();
            if (transport == client_transports_.end()) {
                return;
            }
            resip::Tuple answer_through = owned->getSource();
            answer_through.mTransportKey = transport->second->getKey();
            owned->setSource(answer_through);
            try {
                owned->header(resip::h_Vias).front().remove(resip::p_rport);
            } catch (const resip::BaseException&) {
                return; // a malformed Via cannot be answered
            }
        }
        UdpTransport::pushRxMsgUp(owned.release());
    }

    // Only requests to a UE come here, with their CANCEL and ACK: answers take a client port.
    void send(std::unique_ptr<resip::SendData> data) override {
        const auto ip = resip::Tuple::inet_ntop(data->destination);
        const auto port =
            client_towards_
                ? client_towards_({ip.data(), ip.size()},
                                  static_cast<std::uint16_t>(data->destination.getPort()))
                : std::nullopt;
        const auto transport = port ? client_transports_.find(*port) : client_transports_.end();
        if (transport != client_transports_.end()) {
            transport->second->send(std::move(data));
        }
    }

private:
    decltype(ProtectedPorts::client_for) client_for_;
    decltype(ProtectedPorts::client_towards) client_towards_;
    std::map<std::uint16_t, resip::Transport*> client_transports_;
};

// The same over TCP (TS 33.203 7.1): requests to a UE go on a connection from a client port to the
// UE's server port. Answers stay on the connection of their request.
class ProtectedServerTcpTransport : public resip::TcpTransport {
public:
    ProtectedServerTcpTransport(resip::Fifo<resip::TransactionMessage>& fifo,
                                const ProtectedPorts& ports,
                                resip::IpVersion version,
                                const resip::Data& address,
                                std::map<std::uint16_t, resip::Transport*> client_transports)
        : TcpTransport(fifo, ports.server, version, address), client_towards_(ports.client_towards),
          client_transports_(std::move(client_transports)) {}

protected:
    void send(std::unique_ptr<resip::SendData> data) override {
        const auto ip = resip::Tuple::inet_ntop(data->destination);
        const auto port =
            client_towards_
                ? client_towards_({ip.data(), ip.size()},
                                  static_cast<std::uint16_t>(data->destination.getPort()))
                : std::nullopt;
        const auto transport = port ? client_transports_.find(*port) : client_transports_.end();
        if (transport != client_transports_.end()) {
            transport->second->send(std::move(data));
        } else {
            TcpTransport::send(std::move(data));
        }
    }

private:
    decltype(ProtectedPorts::client_towards) client_towards_;
    std::map<std::uint16_t, resip::Transport*> client_transports_;
};

} // namespace

Source source_of(const resip::SipMessage& message) {
    const auto& source = message.getSource();
    const auto ip = resip::Tuple::inet_ntop(source);
    return {.ip = {ip.data(), ip.size()},
            .port = static_cast<std::uint16_t>(source.getPort()),
            .local_port =
                static_cast<std::uint16_t>(message.getReceivedTransportTuple().getPort())};
}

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
        const resip::Data address(config.address);
        const auto listen = [&](resip::TransportType type, std::uint16_t port) {
            return stack_->addTransport(type, port, version, resip::StunDisabled, address);
        };
        if (!config.udp && !config.tcp) {
            throw std::runtime_error("SIP endpoint " + config.name + " has no transport");
        }
        try {
            if (config.udp) {
                listen(resip::UDP, config.port);
            }
            if (config.tcp) {
                listen(resip::TCP, config.port);
            }
            if (const auto& ports = config.protected_ports) {
                std::map<std::uint16_t, resip::Transport*> clients;
                std::map<std::uint16_t, resip::Transport*> tcp_clients;
                for (const auto port : ports->clients) {
                    clients[port] = listen(resip::UDP, port);
                    // Its connections leave from the port itself.
                    tcp_clients[port] =
                        stack_->addTransport(resip::TCP,
                                             port,
                                             version,
                                             resip::StunDisabled,
                                             address,
                                             resip::Data::Empty,
                                             resip::Data::Empty,
                                             resip::SecurityTypes::DynamicTLS,
                                             RESIP_TRANSPORT_FLAG_SYMMETRIC_CONNECTIONS);
                }
                stack_->addTransport(std::make_unique<ProtectedServerTransport>(
                    stack_->stateMacFifo(), *ports, version, address, std::move(clients)));
                stack_->addTransport(std::make_unique<ProtectedServerTcpTransport>(
                    stack_->stateMacFifo(), *ports, version, address, std::move(tcp_clients)));
            }
        } catch (const resip::BaseException& error) {
            throw std::runtime_error("SIP endpoint " + config.name + " cannot listen on " +
                                     config.address + ":" + std::to_string(config.port) +
                                     " or its protected ports: " + error.getMessage().c_str());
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
    void cancel(const resip::Data& transaction_id, const resip::Tokens* reasons) {
        stack_->cancelClientInviteTransaction(transaction_id, reasons);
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

void Endpoint::cancel(const resip::Data& transaction_id, const resip::Tokens* reasons) {
    impl_->cancel(transaction_id, reasons);
}

} // namespace ims_sip
