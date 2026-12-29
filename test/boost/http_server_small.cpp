#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/version.hpp>
#include <boost/asio.hpp>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace beast = boost::beast;
namespace http = beast::http;
namespace net = boost::asio;
using tcp = boost::asio::ip::tcp;

class http_connection : public std::enable_shared_from_this<http_connection>
{
public:
    explicit http_connection(tcp::socket socket)
        : socket_(std::move(socket))
    {
    }

    void start()
    {
        read_request();
    }

private:
    tcp::socket socket_;
    beast::flat_buffer buffer_{8192};
    http::request<http::string_body> request_;
    http::response<http::string_body> response_;

    void read_request()
    {
        auto self = shared_from_this();
        request_ = {};

        http::async_read(
            socket_,
            buffer_,
            request_,
            [self](beast::error_code ec, std::size_t)
            {
                if(!ec)
                    self->process_request();
            });
    }

    void process_request()
    {
        response_ = {};
        response_.version(request_.version());
        response_.keep_alive(request_.keep_alive());

        if(request_.method() == http::verb::get)
        {
            response_.result(http::status::ok);
            response_.set(http::field::server, "Beast");
            response_.set(http::field::content_type, "text/plain");
            response_.body() = "Hello, World!";
        }
        else
        {
            response_.result(http::status::bad_request);
            response_.set(http::field::content_type, "text/plain");
            response_.body() = "Invalid request-method";
        }

        response_.prepare_payload();
        write_response();
    }

    void write_response()
    {
        auto self = shared_from_this();
        bool keep_alive = response_.keep_alive();

        http::async_write(
            socket_,
            response_,
            [self, keep_alive](beast::error_code ec, std::size_t)
            {
                if(ec)
                    return;

                if(keep_alive)
                {
                    self->read_request();
                }
                else
                {
                    self->socket_.shutdown(tcp::socket::shutdown_send, ec);
                }
            });
    }
};

void do_accept(tcp::acceptor& acceptor)
{
    acceptor.async_accept(
        net::make_strand(acceptor.get_executor()),
        [&acceptor](beast::error_code ec, tcp::socket socket)
        {
            if(!ec)
                std::make_shared<http_connection>(std::move(socket))->start();
            do_accept(acceptor);
        });
}

int main(int argc, char* argv[])
{
    try
    {
        if(argc < 3)
        {
            std::cerr << "Usage: " << argv[0] << " <address> <port> [threads]\n";
            return EXIT_FAILURE;
        }

        auto const address = net::ip::make_address(argv[1]);
        unsigned short port = static_cast<unsigned short>(std::atoi(argv[2]));
        int threads = (argc >= 4) ? std::max(1, std::atoi(argv[3]))
                                  : std::max(1u, std::thread::hardware_concurrency());

        net::io_context ioc{threads};
        tcp::acceptor acceptor{ioc, {address, port}};
        do_accept(acceptor);

        std::vector<std::thread> workers;
        workers.reserve(threads - 1);
        for(int i = 0; i < threads - 1; ++i)
            workers.emplace_back([&ioc] { ioc.run(); });

        ioc.run();
        for(auto& t : workers)
            t.join();
    }
    catch(std::exception const& e)
    {
        std::cerr << "Error: " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
}
