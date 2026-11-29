// ngnet's browser transport (src/transport_web.c), an Emscripten --js-library:
// the browser's RTCPeerConnection for a game's connection to a server through
// a master server's signalling. The callbacks only queue what arrived; the
// program's main loop drains the queues from C (transport_service), so no game
// code ever runs from a callback. Main browser thread only.
//
// The contract with the game server:
// - two DataChannels made before the offer: "reliable" (the defaults) is
//   channel 0, "unreliable" (unordered, no retransmits) channel 1;
// - no trickle ICE: the offer is posted once gathering is complete, to the
//   URL C gives (<master>/v1/servers/<id>/offer or <master>/v1/join/<code>/offer)
//   {"sdp"}, answered {"sdp"};
// - text is control: our "connect <n>" first on "reliable" once both are open
//   (n: the opaque connect data), the server's "disconnect <reason>" before it
//   closes; binary is one game packet. Nothing here reads them.
//
// Link with: emcc ... --js-library web/ngnet_web.js

addToLibrary({
	$NGNet: {
		rtc: null,
		// the event types of transport.h
		CONNECT: 1,
		RECEIVE: 2,
		DISCONNECT: 3,
	},

	ngnet_rtc_close__deps: ['$NGNet'],
	ngnet_rtc_close: function() {
		var c = NGNet.rtc;
		NGNet.rtc = null;
		if(!c)
			return;
		c.closed = true;
		clearTimeout(c.timer);
		clearInterval(c.stats);
		c.channels.forEach(function(channel) {
			if(channel)
				try { channel.close(); } catch(e) {}
		});
		if(c.pc)
			try { c.pc.close(); } catch(e) {}
	},

	ngnet_rtc_connect__deps: ['$NGNet', 'ngnet_rtc_close'],
	ngnet_rtc_connect: function(offerUrl, iceList, connectData) {
		_ngnet_rtc_close();
		var offerEndpoint = UTF8ToString(offerUrl), stun = UTF8ToString(iceList);

		// the ICE servers: the server's own list from its row on our master
		// (a JSON array of {urls, username, credential}: its STUN and TURN),
		// or STUN URLs separated by commas (SP_STUN, the default). Only the
		// fields RTCPeerConnection knows are kept, and only strings
		function iceServers(text) {
			if(text.charAt(0) !== '[')
				return text ? [{urls: text.split(',')}] : [];
			var list = [];
			try {
				JSON.parse(text).forEach(function(s) {
					if(!s || typeof s !== 'object')
						return;
					var urls = typeof s.urls === 'string' ? [s.urls]
						: Array.isArray(s.urls) ? s.urls.filter(function(u) { return typeof u === 'string'; }) : [];
					if(!urls.length)
						return;
					var entry = {urls: urls};
					if(typeof s.username === 'string')
						entry.username = s.username;
					if(typeof s.credential === 'string')
						entry.credential = s.credential;
					list.push(entry);
				});
			} catch(e) {
				console.warn('webrtc: the server\'s ice_servers are not JSON: ' + e);
			}
			return list;
		}
		var c = {queue: [], status: 0, text: '', pc: null, channels: [null, null], open: 0, connected: false,
				 closed: false, rtt: 0, timer: 0, stats: 0};
		NGNet.rtc = c;

		// the end of it, once: a DISCONNECT event (with ENet's reason), then
		// nothing more is queued. status and text say why it never opened
		function end(reason, status, text) {
			if(c.closed)
				return;
			c.closed = true;
			if(status !== undefined) {
				c.status = status;
				c.text = text || '';
			}
			c.queue.push({type: NGNet.DISCONNECT, reason: reason >>> 0});
			clearTimeout(c.timer);
			clearInterval(c.stats);
			if(c.pc)
				try { c.pc.close(); } catch(e) {}
		}

		// nothing in time (the master waits 10 s for the server's answer,
		// ICE and DTLS take the rest): "No response", as ENet's 2.5 s are
		c.timer = setTimeout(function() { end(0); }, 20000);

		var servers = iceServers(stun);
		var pc;
		try {
			pc = new RTCPeerConnection({iceServers: servers});
		} catch(e) {
			end(0, -2);
			return;
		}
		c.pc = pc;

		var reliable = pc.createDataChannel('reliable');
		var unreliable = pc.createDataChannel('unreliable', {ordered: false, maxRetransmits: 0});
		[reliable, unreliable].forEach(function(channel, n) {
			channel.binaryType = 'arraybuffer';
			c.channels[n] = channel;
			channel.onopen = function() {
				if(c.closed || ++c.open < 2)
					return;
				try {
					reliable.send('connect ' + (connectData >>> 0));
				} catch(e) {
					end(0);
					return;
				}
				c.connected = true;
				clearTimeout(c.timer);
				c.queue.push({type: NGNet.CONNECT});
				c.stats = setInterval(function() { rtt(c); }, 1000);
			};
			channel.onmessage = function(event) {
				if(c.closed)
					return;
				if(typeof event.data === 'string') {
					var m = /^disconnect (\d+)/.exec(event.data);
					if(m)
						end(parseInt(m[1], 10));
					else
						console.log('webrtc: control message ignored: ' + event.data.slice(0, 64));
					return;
				}
				c.queue.push({type: NGNet.RECEIVE, channel: n, data: new Uint8Array(event.data)});
			};
			// closed without a "disconnect": lost, as an ENet timeout (0)
			channel.onclose = function() { end(0); };
		});
		pc.onconnectionstatechange = function() {
			if(pc.connectionState === 'failed' || pc.connectionState === 'closed')
				end(0);
		};

		// every candidate in the offer (no trickle). A STUN server that
		// never answers would hold gathering for long: what was gathered in
		// 5 s goes
		function gathered() {
			return new Promise(function(resolve) {
				if(pc.iceGatheringState === 'complete')
					return resolve();
				var t = setTimeout(resolve, 5000);
				pc.addEventListener('icegatheringstatechange', function() {
					if(pc.iceGatheringState === 'complete') {
						clearTimeout(t);
						resolve();
					}
				});
			});
		}

		pc.createOffer().then(function(offer) {
			return pc.setLocalDescription(offer);
		}).then(gathered).then(function() {
			if(c.closed)
				return;
			return fetch(offerEndpoint, {
				method: 'POST',
				headers: {'Content-Type': 'application/json'},
				body: JSON.stringify({sdp: pc.localDescription.sdp}),
			}).then(function(response) {
				return response.text().then(function(body) {
					var answer = null;
					try { answer = JSON.parse(body); } catch(e) {}
					if(c.closed)
						return;
					if(response.status !== 200 || !answer || !answer.sdp) {
						end(0, response.status === 200 ? 502 : response.status, answer && answer.error);
						return;
					}
					return pc.setRemoteDescription({type: 'answer', sdp: answer.sdp});
				});
			}, function() {
				end(0, -1);
			});
		}).catch(function(e) {
			console.warn('webrtc: ' + e);
			end(0);
		});

		function rtt(c) {
			if(c.closed)
				return;
			c.pc.getStats().then(function(report) {
				var pair = null, selected = null;
				report.forEach(function(s) {
					if(s.type === 'transport' && s.selectedCandidatePairId)
						selected = s.selectedCandidatePairId;
				});
				report.forEach(function(s) {
					if(s.type === 'candidate-pair' && (s.id === selected || (!selected && s.nominated && s.state === 'succeeded')))
						pair = s;
				});
				if(pair && pair.currentRoundTripTime !== undefined)
					c.rtt = Math.round(pair.currentRoundTripTime * 1000);
			}).catch(function() {});
		}
	},

	// the next event: info[0] its type, info[1] its length, info[2] the
	// disconnect reason. 0 when none
	ngnet_rtc_peek__deps: ['$NGNet'],
	ngnet_rtc_peek: function(info) {
		var c = NGNet.rtc;
		if(!c || !c.queue.length)
			return 0;
		var e = c.queue[0];
		HEAP32[info >> 2] = e.type;
		HEAP32[(info >> 2) + 1] = e.data ? e.data.length : 0;
		HEAP32[(info >> 2) + 2] = e.reason || 0;
		return 1;
	},

	// takes the event peeked, its packet copied into `into`
	ngnet_rtc_pop__deps: ['$NGNet'],
	ngnet_rtc_pop: function(into) {
		var c = NGNet.rtc;
		if(!c || !c.queue.length)
			return;
		var e = c.queue.shift();
		if(into && e.data)
			HEAPU8.set(e.data, into);
	},

	ngnet_rtc_send__deps: ['$NGNet'],
	ngnet_rtc_send: function(n, data, length) {
		var c = NGNet.rtc;
		var channel = c && !c.closed ? c.channels[n] : null;
		if(!channel || channel.readyState !== 'open')
			return 0;
		// the movement repeats whole in the next packet: one stuck behind
		// a slow link is better dropped than queued
		if(n === 1 && channel.bufferedAmount > 65536)
			return 0;
		try {
			// a copy: the wasm's memory is shared, which send() refuses
			channel.send(HEAPU8.slice(data, data + length));
		} catch(e) {
			return 0;
		}
		return 1;
	},

	ngnet_rtc_rtt__deps: ['$NGNet'],
	ngnet_rtc_rtt: function() {
		return NGNet.rtc ? NGNet.rtc.rtt : 0;
	},

	// why it never opened: the HTTP status of the offer (0 nothing came, -1
	// the master unreachable, -2 no WebRTC here), the server's text in `text`
	ngnet_rtc_error__deps: ['$NGNet'],
	ngnet_rtc_error: function(text, size) {
		var c = NGNet.rtc;
		if(!c)
			return 0;
		stringToUTF8(c.text || '', text, size);
		return c.status;
	},

});
