

# Run

run server

    ./webrtc_server

navigate browser to my website stream.html

html files stored in /usr/share/nginx/...

# Troubleshooting

After getting webrtcbin installed, the stream server was able to create the pipeline when
a client connected.
However, during the setup process (which I dont understand yet)
there is an error:

    OperationError: Failed to execute 'setRemoteDescription' on 'RTCPeerConnection': Failed to parse SessionDescription. a=fingerprint:sha-256 (null) Failed to create fingerprint from the digest.

which occurs at this line

     await pc.setRemoteDescription(new RTCSessionDescription(data));

which is called after receiving a message from the websocket with type "answer".



