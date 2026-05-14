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
#define SERVER_PORT 8000

constexpr uint32_t WIDTH = 640;
constexpr uint32_t HEIGHT = 480;

GMainLoop *loop;
GstElement *pipeline, *webrtcbin;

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
		std::cout << "frame " << frame << "\n";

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
void handle_websocket_session(tcp::socket socket)
{
	std::cout << "websocket handler\n";
	try
	{
		//websocket::stream<tcp::socket> ws{std::move(socket)};
		//websocket::stream<tcp::socket> ws(std::move(socket));
		

		std::cout << "construct websocket stream\n";

		WEBSOCKET_STREAM ws(std::move(socket), ctx);

		std::cout << "ws.acceot\n";

		ws.accept();

		std::cout << "WebSocket connection accepted" << std::endl;

		GstStateChangeReturn ret;
		GError *error = NULL;

		streamer_init();

		// connect webrtc to websocket

		g_signal_connect(webrtcbin, "on-negotiation-needed", G_CALLBACK(on_negotiation_needed), &ws);
		g_signal_connect(webrtcbin, "on-ice-candidate", G_CALLBACK(on_ice_candidate), &ws);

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
			ws.read(buffer);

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
				GstPromise *promise = gst_promise_new_with_change_func(on_set_remote_description, &ws, NULL);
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


void start_server()
{
	try
	{
		//std::string file_cert_chain = "/etc/pki/nginx/server.crt";
		//std::string file_private_key = "/etc/pki/nginx/private/server.key";
        	std::string file_cert_chain = "server.crt";
		std::string file_private_key = "server.key";

		//ssl::context ctx(ssl::context::sslv23);
		ctx.set_options(
				ssl::context::default_workarounds
				| ssl::context::no_sslv2
				| ssl::context::single_dh_use);

		// Load certificate and key
		ctx.use_certificate_chain_file(file_cert_chain); // Certificate chain
		ctx.use_private_key_file(file_private_key, ssl::context::pem); // Private key



		net::io_context ioc{1};
		tcp::acceptor acceptor{ioc, tcp::endpoint{tcp::v4(), SERVER_PORT}};

		for (;;)
		{
			tcp::socket socket{ioc};
			acceptor.accept(socket);
			std::cout << "Accepted new TCP connection" << std::endl;
			std::thread{handle_websocket_session, std::move(socket)}.detach();
		}
	}
	catch (std::exception const& e)
	{
		std::cerr << "Exception: " << e.what() << std::endl;
	}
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

	std::thread server_thread(start_server);


	std::cout << "g_main_loop_run\n";
	g_main_loop_run(loop);





	std::cout << "join\n";


	server_thread.join();

	gst_element_set_state(pipeline, GST_STATE_NULL);
	gst_object_unref(pipeline);
	g_main_loop_unref(loop);

	std::cout << "WebRTC server stopped" << std::endl;

	return 0;
}


