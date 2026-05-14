#define GST_USE_UNSTABLE_API
#include <gst/gst.h>
#include <gst/webrtc/webrtc.h>
#include <gst/app/gstappsrc.h>
#include <boost/beast.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/json.hpp>
#include <iostream>
#include <thread>

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;
using namespace boost::json;

#define STUN_SERVER "stun://stun.l.google.com:19302"

//#define SERVER_PORT 8000
#define SERVER_PORT 3000

constexpr uint32_t WIDTH = 640;
constexpr uint32_t HEIGHT = 480;

GMainLoop *loop;
GstElement *pipeline, *webrtcbin;

ssl::context ctx(ssl::context::tlsv12);

//websocket::stream<ssl::stream<tcp::socket>>

void fail(beast::error_code ec, char const* what)
{
    std::cerr << what << ": " << ec.message() << "\n";
}

void send_ice_candidate_message(websocket::stream<tcp::socket>& ws, guint mlineindex, gchar *candidate)
{
	std::cout << "Sending ICE candidate: mlineindex=" << mlineindex << ", candidate=" << candidate << std::endl;

	object ice_json;
	ice_json["candidate"] = candidate;
	ice_json["sdpMLineIndex"] = mlineindex;

	object msg_json;
	msg_json["type"] = "candidate";
	msg_json["ice"] = ice_json;

	std::string text = serialize(msg_json);
	ws.write(net::buffer(text));

	std::cout << "ICE candidate sent" << std::endl;
}
void on_answer_created(GstPromise *promise, gpointer user_data)
{
	std::cout << "Answer created" << std::endl;

	websocket::stream<tcp::socket>* ws = static_cast<websocket::stream<tcp::socket>*>(user_data);

	GstWebRTCSessionDescription *answer = NULL;

	const GstStructure *reply = gst_promise_get_reply(promise);

	gst_structure_get(reply, "answer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &answer, NULL);

	GstPromise *local_promise = gst_promise_new();

	g_signal_emit_by_name(webrtcbin, "set-local-description", answer, local_promise);

	object sdp_json;
	sdp_json["type"] = "answer";
	sdp_json["sdp"] = gst_sdp_message_as_text(answer->sdp);
	std::string text = serialize(sdp_json);
	ws->write(net::buffer(text));

	std::cout << "Local description set and answer sent: " << text << std::endl;

	gst_webrtc_session_description_free(answer);
}
void on_negotiation_needed(GstElement *webrtc, gpointer user_data)
{
	std::cout << "Negotiation needed" << std::endl;
}

void on_set_remote_description(GstPromise *promise, gpointer user_data)
{
	std::cout << "Remote description set, creating answer" << std::endl;

	websocket::stream<tcp::socket>* ws = static_cast<websocket::stream<tcp::socket>*>(user_data);

	GstPromise *answer_promise = gst_promise_new_with_change_func(on_answer_created, ws, NULL);

	g_signal_emit_by_name(webrtcbin, "create-answer", NULL, answer_promise);
}

void on_ice_candidate(GstElement *webrtc, guint mlineindex, gchar *candidate, gpointer user_data)
{
	std::cout << "ICE candidate generated: mlineindex=" << mlineindex << ", candidate=" << candidate << std::endl;

	websocket::stream<tcp::socket>* ws = static_cast<websocket::stream<tcp::socket>*>(user_data);

	send_ice_candidate_message(*ws, mlineindex, candidate);
}
void on_ice_candidate_error(GstElement *webrtc)
{
}

GstElement * appsrc;

int frame_num = 1;

void push_frame(uint8_t* data, size_t size)
{
	GstBuffer* buffer = gst_buffer_new_allocate(nullptr, size, nullptr);

	GstMapInfo map;
	gst_buffer_map(buffer, &map, GST_MAP_WRITE);

	memcpy(map.data, data, size);

	gst_buffer_unmap(buffer, &map);

	GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(frame_num, GST_SECOND, 30);
	GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(1, GST_SECOND, 30);

	gst_app_src_push_buffer(GST_APP_SRC(appsrc), buffer);

	frame_num++;
}

void generator_thread()
{

	std::vector<uint8_t> framebuffer(WIDTH * HEIGHT * 4);

	for (uint32_t frame = 0; ; ++frame)
	{
		//std::cout << "frame " << frame << "\n";

		for (uint32_t y = 0; y < HEIGHT; ++y)
		{
			for (uint32_t x = 0; x < WIDTH; ++x)
			{
				size_t idx = (y * WIDTH + x) * 4;

				framebuffer[idx + 0] = (x + frame) % 255;
				framebuffer[idx + 1] = (y + frame) % 255;
				framebuffer[idx + 2] = frame % 255;
				framebuffer[idx + 3] = 255;
			}
		}

		push_frame(framebuffer.data(), framebuffer.size());

		usleep(33000);
	}

}
void streamer_init()
{
	pipeline = gst_pipeline_new("pipeline");

	appsrc = gst_element_factory_make("appsrc", "source");
	GstElement *videoconvert = gst_element_factory_make("videoconvert", "convert");
	GstElement *queue = gst_element_factory_make("queue", "queue");
	GstElement *vp8enc = gst_element_factory_make("vp8enc", "encoder");
	GstElement *rtpvp8pay = gst_element_factory_make("rtpvp8pay", "pay");
	webrtcbin = gst_element_factory_make("webrtcbin", "sendrecv");

	if (!pipeline)  { g_printerr("pipeline could not be created.\n"); return; }
	if (!appsrc)    { g_printerr("appsrc could not be created.\n"); return; }
	if (!webrtcbin) { g_printerr("webrtcbin could not be created.\n"); return; }

	if (!pipeline || !appsrc || !videoconvert || !queue || !vp8enc || !rtpvp8pay || !webrtcbin)
	{
		g_printerr("Not all elements could be created.\n");
		return;
	}


	//g_object_set(v4l2src, "device", "/dev/video0", NULL);
	g_object_set(vp8enc, "deadline", 1, NULL);

	gst_bin_add_many(GST_BIN(pipeline), appsrc, videoconvert, queue, vp8enc, rtpvp8pay, webrtcbin, NULL);

	if (!gst_element_link_many(appsrc, videoconvert, queue, vp8enc, rtpvp8pay, NULL))
	{
		g_printerr("Elements could not be linked.\n");
		gst_object_unref(pipeline);
		return;
	}

	GstPad *rtp_src_pad = gst_element_get_static_pad(rtpvp8pay, "src");

	//GstPad *webrtc_sink_pad = gst_element_get_request_pad(webrtcbin, "sink_%u");
	GstPad *webrtc_sink_pad = gst_element_request_pad_simple(webrtcbin, "sink_%u");

	gst_pad_link(rtp_src_pad, webrtc_sink_pad);
	gst_object_unref(rtp_src_pad);
	gst_object_unref(webrtc_sink_pad);

}


void start_server()
{
	try
	{
		//std::string file_cert_chain = "/etc/pki/nginx/server.crt";
		//std::string file_private_key = "/etc/pki/nginx/private/server.key";



		net::io_context ioc{1};
		tcp::acceptor acceptor{ioc, tcp::endpoint{tcp::v4(), SERVER_PORT}};

		for (;;)
		{
			tcp::socket socket{ioc};
			acceptor.accept(socket);
			std::cout << "Accepted new TCP connection" << std::endl;
			//std::thread{handle_websocket_session, std::move(socket)}.detach();
		}
	}
	catch (std::exception const& e)
	{
		std::cerr << "Exception: " << e.what() << std::endl;
	}
}

void webrtc_init(GstElement *webrtcbin)
{
	std::cout << "webrtc init\n";
	GObject *ice_agent = NULL;
	gboolean ret = FALSE;

	const gchar* ip_address = "35.84.185.164";


	g_object_set(webrtcbin, "stun-server", "stun://stun.l.google.com:19302", NULL);

	
	// 1. Get the ICE agent from webrtcbin
	g_object_get(webrtcbin, "ice-agent", &ice_agent, NULL);

	if (ice_agent) {
		// 2. Emit the 'add-local-ip-address' signal on the agent
		// This adds the IP to the gathering list and stops auto-gathering.
		g_signal_emit_by_name(ice_agent, "add-local-ip-address", ip_address, &ret);

		if (ret) {
			g_print("Successfully added local IP: %s\n", ip_address);
		} else {
			g_printerr("Failed to add local IP: %s\n", ip_address);
		}




		// Set your desired port range
		g_object_set(ice_agent, "min-rtp-port", 10000, NULL);
		g_object_set(ice_agent, "max-rtp-port", 10010, NULL);

		// use UDP
		g_object_set(ice_agent, "ice-udp", TRUE, NULL);
		g_object_set(ice_agent, "ice-tcp", FALSE, NULL);

		g_object_unref(ice_agent);
	} else {
		std::cout << "failed to get ice agent\n";
	}


	// set port range

	/* got error that this property doesnt exist
	   g_object_set(G_OBJECT(webrtcbin), 
	   "min-rtp-port", 10000, 
	   "max-rtp-port", 10010, 
	   NULL);
	   */

}

class session : public std::enable_shared_from_this<session>
{
	private:
		websocket::stream<tcp::socket> ws_;
		//websocket::stream<ssl::stream<beast::tcp_stream>> ws_;
		//websocket::stream<beast::ssl_stream<tcp::socket>> ws_;

		beast::flat_buffer buffer_;

	public:
		~session()
		{
			std::cout << "session destructor\n";
		}

		session(tcp::socket&& socket)
			: ws_(std::move(socket))
		{
		}

		void run()
		{
			std::cout << "session run\n";
			net::dispatch(
					ws_.get_executor(),
					beast::bind_front_handler(
						&session::on_run,
						shared_from_this()));
		}

		// Start the asynchronous operation
		void on_run()
		{
			std::cout << "session on_run\n";
			// Set the timeout.
			//beast::get_lowest_layer(ws_).expires_after(std::chrono::seconds(30));

			std::string host("www.spacenav2.link");

			std::cout << "ws async accept\n";
			ws_.async_accept(
					beast::bind_front_handler(
						&session::on_accept,
						shared_from_this()));
		}


		void
			on_accept(beast::error_code ec)
			{
				if(ec) return fail(ec, "accept");

				// Read a message
				//do_read();
				do_streaming();
			}

		void
			do_read()
			{
				// Read a message into our buffer
				ws_.async_read(
						buffer_,
						beast::bind_front_handler(
							&session::on_read,
							shared_from_this()));
			}

		void
			on_read(
					beast::error_code ec,
					std::size_t bytes_transferred)
			{
				boost::ignore_unused(bytes_transferred);

				// This indicates that the session was closed
				if(ec == websocket::error::closed)
					return;

				if(ec)
					return fail(ec, "read");

				// Echo the message
				ws_.text(ws_.got_text());
				ws_.async_write(
						buffer_.data(),
						beast::bind_front_handler(
							&session::on_write,
							shared_from_this()));
			}

		void
			on_write(
					beast::error_code ec,
					std::size_t bytes_transferred)
			{
				boost::ignore_unused(bytes_transferred);

				if(ec)
					return fail(ec, "write");

				// Clear the buffer
				buffer_.consume(buffer_.size());

				// Do another read
				do_read();
			}
		void do_streaming()
		{
			std::cout << "do streaming\n";
			try
			{
				//websocket::stream<tcp::socket> ws{std::move(socket)};
				//websocket::stream<tcp::socket> ws(std::move(socket));

				GstStateChangeReturn ret;
				GError *error = NULL;

				streamer_init();

				webrtc_init(webrtcbin);

				// connect webrtc to websocket

				g_signal_connect(webrtcbin, "on-negotiation-needed", G_CALLBACK(on_negotiation_needed), &ws_);
				g_signal_connect(webrtcbin, "on-ice-candidate", G_CALLBACK(on_ice_candidate), &ws_);
				//g_signal_connect(webrtcbin, "on-ice-candidate-error", G_CALLBACK(on_ice_candidate_error), &ws_);

				ret = gst_element_set_state(pipeline, GST_STATE_PLAYING);

				if (ret == GST_STATE_CHANGE_FAILURE)
				{
					g_printerr("Unable to set the pipeline to the playing state.\n");
					gst_object_unref(pipeline);
					return;
				}

				std::cout << "GStreamer pipeline set to playing" << std::endl;

				std::thread server_thread(generator_thread);

				// wait for mnessages

				for (;;)
				{
					beast::flat_buffer buffer;
					ws_.read(buffer);

					auto text = beast::buffers_to_string(buffer.data());
					value jv = parse(text);
					object obj = jv.as_object();
					std::string type = obj["type"].as_string().c_str();

					if (type == "offer")
					{
						std::cout << "Received offer: " << text << std::endl;

						std::string sdp = obj["sdp"].as_string().c_str();

						GstSDPMessage *sdp_message;

						gst_sdp_message_new_from_text(sdp.c_str(), &sdp_message);

						GstWebRTCSessionDescription *offer = gst_webrtc_session_description_new(
								GST_WEBRTC_SDP_TYPE_OFFER, sdp_message);

						GstPromise *promise = gst_promise_new_with_change_func(
								on_set_remote_description, &ws_, NULL);

						g_signal_emit_by_name(webrtcbin, "set-remote-description", offer, promise);

						gst_webrtc_session_description_free(offer);

						std::cout << "Setting remote description" << std::endl;
					}
					else if (type == "candidate")
					{
						std::cout << "Received ICE candidate: " << text << std::endl;

						object ice = obj["ice"].as_object();
						std::string candidate = ice["candidate"].as_string().c_str();
						guint sdpMLineIndex = ice["sdpMLineIndex"].as_int64();
						g_signal_emit_by_name(webrtcbin, "add-ice-candidate", sdpMLineIndex, candidate.c_str());

						std::cout << "Added ICE candidate" << std::endl;
					}
					else
					{
						std::cout << "Received " << type << std::endl;
					}
				}
			}
			catch (beast::system_error const& se)
			{
				if (se.code() != websocket::error::closed)
				{
					std::cerr << "Error: " << se.code().message() << std::endl;
				}
			}
			catch (std::exception const& e)
			{
				std::cerr << "Exception: " << e.what() << std::endl;
			}
		}
};
class sessionSSL : public std::enable_shared_from_this<sessionSSL>
{
	private:
		websocket::stream<ssl::stream<tcp::socket>> ws_;
		//websocket::stream<tcp::socket> ws_;
		//websocket::stream<ssl::stream<beast::tcp_stream>> ws_;
		//websocket::stream<beast::ssl_stream<tcp::socket>> ws_;

		beast::flat_buffer buffer_;

	public:
		~sessionSSL()
		{
			std::cout << "session destructor\n";
		}
		// Take ownership of the socket
		sessionSSL(tcp::socket&& socket, ssl::context& ctx)
			: ws_(std::move(socket), ctx)
		{
		}
		// Get on the correct executor
		void run()
		{
			std::cout << "session run\n";
			// We need to be executing within a strand to perform async operations
			// on the I/O objects in this session. Although not strictly necessary
			// for single-threaded contexts, this example code is written to be
			// thread-safe by default.
			net::dispatch(
					ws_.get_executor(),
					beast::bind_front_handler(
						&sessionSSL::on_run,
						shared_from_this()));
		}

		// Start the asynchronous operation
		void on_run()
		{
			std::cout << "session on_run\n";
			// Set the timeout.
			//beast::get_lowest_layer(ws_).expires_after(std::chrono::seconds(30));

			std::string host("www.spacenav2.link");

			if(false) {
				std::cout << "SSL_set_tlsext_host_name\n";

				if(!SSL_set_tlsext_host_name(
							ws_.next_layer().native_handle(),
							host.c_str())) {
					beast::error_code ec{static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()};
					throw beast::system_error{ec};
				}

				std::cout << "SSL_set1_host\n";

				if(!SSL_set1_host(ws_.next_layer().native_handle(), host.c_str())) {
					boost::beast::error_code ec{
						static_cast<int>(::ERR_get_error()), 
							boost::asio::error::get_ssl_category()
					};
					throw boost::beast::system_error{ec};
				}
			}
			// Perform the SSL handshake
			ws_.next_layer().async_handshake(
					ssl::stream_base::server,
					beast::bind_front_handler(
						&sessionSSL::on_handshake,
						shared_from_this()));
		}

		void
			on_handshake(beast::error_code ec)
			{
				if(ec) {
					//if(ec == ssl::error::stream_truncated) {
					//	std::cout << "stream truncated ok?\n";
					//} else 
					{
						return fail(ec, "on_handshake error");
					}
				}

				// Turn off the timeout on the tcp_stream, because
				// the websocket stream has its own timeout system.
				//beast::get_lowest_layer(ws_).expires_never();


				// Set suggested timeout settings for the websocket
				std::cout << "ws set option\n";
				ws_.set_option(
						websocket::stream_base::timeout::suggested(
							beast::role_type::server));

				// Set a decorator to change the Server of the handshake
				std::cout << "ws set option\n";
				ws_.set_option(websocket::stream_base::decorator(
							[](websocket::response_type& res)
							{
							res.set(http::field::server,
									std::string(BOOST_BEAST_VERSION_STRING) +
									" websocket-server-async-ssl");
							}));

				// Accept the websocket handshake
				std::cout << "ws async accept\n";
				ws_.async_accept(
						beast::bind_front_handler(
							&sessionSSL::on_accept,
							shared_from_this()));
			}

		void
			on_accept(beast::error_code ec)
			{
				if(ec)
					return fail(ec, "accept");

				// Read a message
				//do_read();
				do_streaming();
			}

		void
			do_read()
			{
				// Read a message into our buffer
				ws_.async_read(
						buffer_,
						beast::bind_front_handler(
							&sessionSSL::on_read,
							shared_from_this()));
			}

		void
			on_read(
					beast::error_code ec,
					std::size_t bytes_transferred)
			{
				boost::ignore_unused(bytes_transferred);

				// This indicates that the session was closed
				if(ec == websocket::error::closed)
					return;

				if(ec)
					return fail(ec, "read");

				// Echo the message
				ws_.text(ws_.got_text());
				ws_.async_write(
						buffer_.data(),
						beast::bind_front_handler(
							&sessionSSL::on_write,
							shared_from_this()));
			}

		void
			on_write(
					beast::error_code ec,
					std::size_t bytes_transferred)
			{
				boost::ignore_unused(bytes_transferred);

				if(ec)
					return fail(ec, "write");

				// Clear the buffer
				buffer_.consume(buffer_.size());

				// Do another read
				do_read();
			}
		void do_streaming()
		{
			std::cout << "do streaming\n";
			try
			{
				//websocket::stream<tcp::socket> ws{std::move(socket)};
				//websocket::stream<tcp::socket> ws(std::move(socket));

				GstStateChangeReturn ret;
				GError *error = NULL;

				streamer_init();

				// connect webrtc to websocket

				g_signal_connect(webrtcbin, "on-negotiation-needed", G_CALLBACK(on_negotiation_needed), &ws_);
				g_signal_connect(webrtcbin, "on-ice-candidate", G_CALLBACK(on_ice_candidate), &ws_);

				ret = gst_element_set_state(pipeline, GST_STATE_PLAYING);

				if (ret == GST_STATE_CHANGE_FAILURE)
				{
					g_printerr("Unable to set the pipeline to the playing state.\n");
					gst_object_unref(pipeline);
					return;
				}

				std::cout << "GStreamer pipeline set to playing" << std::endl;

				std::thread server_thread(generator_thread);

				// wait for mnessages

				for (;;)
				{
					beast::flat_buffer buffer;
					ws_.read(buffer);

					auto text = beast::buffers_to_string(buffer.data());
					value jv = parse(text);
					object obj = jv.as_object();
					std::string type = obj["type"].as_string().c_str();

					if (type == "offer")
					{
						std::cout << "Received offer: " << text << std::endl;

						std::string sdp = obj["sdp"].as_string().c_str();

						GstSDPMessage *sdp_message;
						gst_sdp_message_new_from_text(sdp.c_str(), &sdp_message);
						GstWebRTCSessionDescription *offer = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_OFFER, sdp_message);
						GstPromise *promise = gst_promise_new_with_change_func(on_set_remote_description, &ws_, NULL);
						g_signal_emit_by_name(webrtcbin, "set-remote-description", offer, promise);
						gst_webrtc_session_description_free(offer);

						std::cout << "Setting remote description" << std::endl;
					}
					else if (type == "candidate")
					{
						std::cout << "Received ICE candidate: " << text << std::endl;

						object ice = obj["ice"].as_object();
						std::string candidate = ice["candidate"].as_string().c_str();
						guint sdpMLineIndex = ice["sdpMLineIndex"].as_int64();
						g_signal_emit_by_name(webrtcbin, "add-ice-candidate", sdpMLineIndex, candidate.c_str());

						std::cout << "Added ICE candidate" << std::endl;
					}
				}
			}
			catch (beast::system_error const& se)
			{
				if (se.code() != websocket::error::closed)
				{
					std::cerr << "Error: " << se.code().message() << std::endl;
				}
			}
			catch (std::exception const& e)
			{
				std::cerr << "Exception: " << e.what() << std::endl;
			}
		}
};

//------------------------------------------------------------------------------

// Accepts incoming connections and launches the sessions
class listener : public std::enable_shared_from_this<listener>
{
	private:
		net::io_context& ioc_;
		ssl::context& ctx_;
		tcp::acceptor acceptor_;

	public:
		listener(
				net::io_context& ioc,
				ssl::context& ctx,
				tcp::endpoint endpoint)
			: ioc_(ioc)
			  , ctx_(ctx)
			  , acceptor_(net::make_strand(ioc))
	{
		beast::error_code ec;

		// Open the acceptor
		acceptor_.open(endpoint.protocol(), ec);
		if(ec)
		{
			fail(ec, "open");
			return;
		}

		// Allow address reuse
		acceptor_.set_option(net::socket_base::reuse_address(true), ec);
		if(ec)
		{
			fail(ec, "set_option");
			return;
		}

		// Bind to the server address
		acceptor_.bind(endpoint, ec);
		if(ec)
		{
			fail(ec, "bind");
			return;
		}

		// Start listening for connections
		acceptor_.listen(
				net::socket_base::max_listen_connections, ec);
		if(ec)
		{
			fail(ec, "listen");
			return;
		}
	}

		// Start accepting incoming connections
		void run()
		{
			do_accept();
		}
	private:
		void
			do_accept()
			{
				// The new connection gets its own strand
				acceptor_.async_accept(
						net::make_strand(ioc_),
						beast::bind_front_handler(
							&listener::on_accept,
							shared_from_this()));
			}

		void
			on_accept(beast::error_code ec, tcp::socket socket)
			{
				if(ec)
				{
					fail(ec, "accept");
				}
				else
				{
					// Create the session and run it
					//auto sess = std::make_shared<sessionSSL>(std::move(socket), ctx_);
					auto sess = std::make_shared<session>(std::move(socket));

					sess->run();
				}

				// Accept another connection
				do_accept();
			}
};
void setup_ssl()
{
	//std::string file_cert_chain = "server.crt";
	//std::string file_private_key = "server.key";

	//Certificate is saved at: /etc/letsencrypt/live/www.spacenav2.link/fullchain.pem
	//Key is saved at:         /etc/letsencrypt/live/www.spacenav2.link/privkey.pem
	std::string file_cert_chain = "/etc/letsencrypt/live/www.spacenav2.link/fullchain.pem";
	std::string file_private_key = "/etc/letsencrypt/live/www.spacenav2.link/privkey.pem";

	//ssl::context ctx(ssl::context::sslv23);
	/*
	   ctx.set_options(
	   ssl::context::default_workarounds
	   | ssl::context::no_sslv2
	   | ssl::context::single_dh_use
	//| ssl::verify_none
	);
	*/
	// Load certificate and key
	ctx.use_certificate_chain_file(file_cert_chain); // Certificate chain
	ctx.use_private_key_file(file_private_key, ssl::context::pem); // Private key

	ctx.set_verify_mode(ssl::verify_peer);
}
int main(int argc, char *argv[])
{
	gst_init(&argc, &argv);
	loop = g_main_loop_new(NULL, FALSE);

	if(false) 
	{
		std::cout << "test\n";
		streamer_init();
		return 0;
	}

	std::cout << "Starting WebRTC server" << std::endl;


	net::io_context ioc;

	//setup_ssl();

	auto const address = net::ip::make_address("0.0.0.0");
	//auto const address = net::ip::make_address("www.spacenav2.link");

	//std::thread server_thread(start_server);
	std::make_shared<listener>(ioc, ctx, tcp::endpoint(address, SERVER_PORT))->run();


	int threads = 2;
	std::vector<std::thread> v;
	v.reserve(threads - 1);
	for(auto i = threads - 1; i > 0; --i)
		v.emplace_back(
				[&ioc]
				{
				ioc.run();
				});


	ioc.run();





	std::cout << "g_main_loop_run\n";
	g_main_loop_run(loop);

	std::cout << "join\n";

	//server_thread.join();

	gst_element_set_state(pipeline, GST_STATE_NULL);
	gst_object_unref(pipeline);
	g_main_loop_unref(loop);

	std::cout << "WebRTC server stopped" << std::endl;

	return 0;
}


