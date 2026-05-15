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

#include <stream.hpp>

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;
using namespace boost::json;

void Stream::init()
{
	pipeline = gst_pipeline_new("pipeline");

	GstElement *src;

	if(media_source == SOURCE_APP)
	{
		appsrc = gst_element_factory_make("appsrc", "source");
		src = appsrc;
		if (!appsrc) { g_printerr("appsrc could not be created.\n"); return; }

		g_object_set(appsrc,
				"is-live", TRUE,
				"format", GST_FORMAT_TIME,
				"do-timestamp", TRUE,
				NULL);

		GstCaps* caps = gst_caps_new_simple(
				"video/x-raw",
				"format", G_TYPE_STRING, "RGBA",
				"width", G_TYPE_INT, width,
				"height", G_TYPE_INT, height,
				"framerate", GST_TYPE_FRACTION, 30, 1,
				NULL);

		gst_app_src_set_caps(GST_APP_SRC(appsrc), caps);
		gst_caps_unref(caps);


	}
	else if(media_source == SOURCE_TEST)
	{
		testsrc = gst_element_factory_make("videotestsrc", "source");
		src = testsrc;

		g_object_set(testsrc, "pattern", 18, NULL);
		g_object_set(testsrc, "is-live", TRUE, NULL);

		if (!testsrc) { g_printerr("testsrc could not be created.\n"); return; }
	}

	GstElement *videoconvert = gst_element_factory_make("videoconvert", "convert");
	GstElement *queue = gst_element_factory_make("queue", "queue");
	GstElement *vp8enc = gst_element_factory_make("vp8enc", "encoder");
	GstElement *rtpvp8pay = gst_element_factory_make("rtpvp8pay", "pay");
	webrtcbin = gst_element_factory_make("webrtcbin", "sendrecv");

	if (!pipeline)  { g_printerr("pipeline could not be created.\n"); return; }
	if (!webrtcbin) { g_printerr("webrtcbin could not be created.\n"); return; }

	if (!pipeline || !src || !videoconvert || !queue || !vp8enc || !rtpvp8pay || !webrtcbin)
	{
		g_printerr("Not all elements could be created.\n");
		return;
	}


	//g_object_set(v4l2src, "device", "/dev/video0", NULL);
	g_object_set(vp8enc, "deadline", 1, NULL);

	gst_bin_add_many(GST_BIN(pipeline), src, videoconvert, queue, vp8enc, rtpvp8pay, webrtcbin, NULL);

	if (!gst_element_link_many(src, videoconvert, queue, vp8enc, rtpvp8pay, NULL))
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
void		Stream::generator_thread()
{
	if(media_source != SOURCE_APP) return;

	std::vector<uint8_t> framebuffer(width * height * 4);

	for (uint32_t frame = 0; ; ++frame)
	{
		if(frame % 10 == 0) std::cout << "frame " << frame << "\n";

		for (uint32_t y = 0; y < height; ++y)
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				size_t idx = (y * width + x) * 4;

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
void		Stream::push_frame(uint8_t* data, size_t size)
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



