

# Run

run server

    ./webrtc_server

navigate browser to my website stream.html

html files stored in /usr/share/nginx/...

# Troubleshooting

## Error...

After getting webrtcbin installed, the stream server was able to create the pipeline when
a client connected.
However, during the setup process (which I dont understand yet)
there is an error:

    OperationError: Failed to execute 'setRemoteDescription' on 'RTCPeerConnection': Failed to parse SessionDescription. a=fingerprint:sha-256 (null) Failed to create fingerprint from the digest.

which occurs at this line

     await pc.setRemoteDescription(new RTCSessionDescription(data));

which is called after receiving a message from the websocket with type "answer".

This error may have been fixed by installing the srtp gstreamer plugin

## Error: webrtcbin and RTCPeerConnection dont make connection

### Context

I believe I now have all the necessary gstreamer plugins installed and working.

I dont get any errors from gstreamer

The wss connection from the client goes through nginx where it is forwarded to my program, so my program
does not need to do any ssl stuff and doesnt use ssl steams.

The signalling websocket connection is made and communicating. ICE candidates and offers are exchanged.

### Symptom

ICE candidates are exchanged but no connection is made

### What I've done so far

I enabled all in and out UDP traffic for the EC2 instance

The server was generating ICE candidates, but only TCP.
And the client seemed to only be generating UDP candidates.
I told server-side ice agent to use UDP only. and now it does seem to generate any ICE candidates.

A web search tells me that the order of ICE candidate exchange and offers could be the problem. Offers need to happen after ICE candidate exchange.

To investigate, make sure you understand where in the code on each side:

- ICE candidate generated and sent
- ICE candidate received
- offer sent
- offset received

What I know

Server

    signaling server recv offer -> set remote desc -> create answer -> set local desc
                                                                    -> send answer

    signaling recv ICE cand -> add ICE cand

    on ICE cand -> send

Client

    signaling recv answer -> set remote desc

    signaling recv ICE cand -> add ICE cand

    on ICE cand -> send

    signalling on open ->
	    add transceiver
        create offer
        set local desc (offer)
        send offer

ITS WORKING

last thing that made it work was removing the code where I set the IP and port range on the server, which had caused the server
to stop generating ICE candidates, which apparently is necessary.

At some point I edited the instance security settings to allow ALL udp and tcp ports, that was probably necessary, or at least theres 
a key range I need to allow






