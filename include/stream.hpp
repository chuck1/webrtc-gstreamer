#ifndef STREAM_HPP
#define STREAM_HPP

#define SOURCE_APP 1
#define SOURCE_TEST 2


class Stream
{
	public:
		void		init();
		void		generator_thread();
		void		push_frame(uint8_t* data, size_t size);
	public:
		GstElement*	pipeline;
		GMainLoop*	loop;
		GstElement* 	webrtcbin;
		GstElement* 	appsrc;
		GstElement* 	testsrc;

		int		media_source = SOURCE_TEST;
		int		frame_num = 1;

		int		width = 640;
		int		height = 480;
};

#endif


