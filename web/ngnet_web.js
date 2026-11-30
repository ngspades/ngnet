// ngnet's browser transport (src/transport_web.c), an Emscripten --js-library:
// the browser's RTCPeerConnection for a game's connection to a server. The
// callbacks only queue what arrived; the program's main loop drains the queues
// from C (transport_service), so no game code ever runs from a callback. Main
// browser thread only.
//
// The contract with the game server:
// - two DataChannels made before the offer: "reliable" (the defaults) is
//   channel 0, "unreliable" (unordered, no retransmits) channel 1;
// - a listed server by WebRTC direct (ngnet_rtc_direct: no offer is sent, the
//   server's answer is built from its row); a friend's room by its code
//   through Atyha (ngnet_rtc_join_code: public Nostr relays carry the offer
//   and the answer). No trickle ICE: the offer goes once gathering is complete;
// - text is control: our "connect <n>" first on "reliable" once both are open
//   (n: the opaque connect data), the server's "disconnect <reason>" before it
//   closes; binary is one game packet. Nothing here reads them.
//
// Link with: emcc ... --js-library web/ngnet_web.js --pre-js web/atyha.global.js
// (a room join needs the global `Atyha`, the npm package atyha@0.1.0's
// dist/atyha.global.js; a <script> tag before the program does as well)

addToLibrary({
	$NGNet: {
		rtc: null,
		// the event types of transport.h
		CONNECT: 1,
		RECEIVE: 2,
		DISCONNECT: 3,

		// the ICE servers: a JSON array of {urls, username, credential} (a
		// row's ice_servers), or STUN URLs separated by commas. Only the
		// fields RTCPeerConnection knows are kept, and only strings
		iceServers: function(text) {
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
				console.warn('webrtc: the ice_servers are not JSON: ' + e);
			}
			return list;
		},

		// One connection: its state (NGNet.rtc), the two channels made before
		// the offer, "connect <n>" once both are open. `signal` does the
		// signalling: it gets makeOffer(iceServers, munge), which makes the
		// peer connection and resolves with its complete offer (no trickle:
		// every candidate gathered, at most 5 s), and resolves with the
		// answer SDP, or rejects with {status, text} for ngnet_rtc_error.
		connect: function(connectData, ms, signal) {
			var c = {queue: [], status: 0, text: '', pc: null, channels: [null, null], open: 0, connected: false,
					 closed: false, rtt: 0, timer: 0, stats: 0, abort: null};
			NGNet.rtc = c;

			// the end of it, once: a DISCONNECT event (with ENet's reason),
			// then nothing more is queued. status and text say why it never
			// opened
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
				if(c.abort)
					try { c.abort.abort(); } catch(e) {}
				if(c.pc)
					try { c.pc.close(); } catch(e) {}
			}

			// nothing in time: "No response", as ENet's 2.5 s are
			c.timer = setTimeout(function() { end(0); }, ms);

			// munge: what our offer becomes before it is ours (WebRTC direct
			// sets its ICE credentials), none for a room
			function makeOffer(servers, munge) {
				if(c.closed)
					return Promise.reject({status: 0});
				var pc;
				try {
					pc = new RTCPeerConnection({iceServers: servers});
				} catch(e) {
					return Promise.reject({status: -2});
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
						c.stats = setInterval(function() { NGNet.rtt(c); }, 1000);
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
				return pc.createOffer().then(function(offer) {
					return pc.setLocalDescription(munge ? {type: 'offer', sdp: munge(offer.sdp)} : offer);
				}).then(function() {
					// no candidates to wait for when nothing is sent
					if(munge)
						return;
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
				}).then(function() {
					return pc.localDescription.sdp;
				});
			}

			signal(makeOffer, c).then(function(answer) {
				if(c.closed || !c.pc)
					return;
				return c.pc.setRemoteDescription({type: 'answer', sdp: answer});
			}).catch(function(e) {
				if(e && typeof e.status === 'number')
					end(0, e.status, e.text);
				else {
					console.warn('webrtc: ' + e);
					end(0);
				}
			});
		},

		rtt: function(c) {
			if(c.closed || !c.pc)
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
		},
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
		if(c.abort)
			try { c.abort.abort(); } catch(e) {}
		c.channels.forEach(function(channel) {
			if(channel)
				try { channel.close(); } catch(e) {}
		});
		if(c.pc)
			try { c.pc.close(); } catch(e) {}
	},

	// A listed server, by WebRTC direct (libp2p's webrtc-direct): no offer
	// goes anywhere. Our offer's ICE username and password are set to one
	// random string R, and the server's answer is built here from its row
	// (address, WebRTC port, DTLS fingerprint): ICE-lite, the same R, one
	// host candidate, DTLS server. The server knows us by the STUN USERNAME
	// "R:R" and makes the peer then; the fingerprint proves it is the
	// listed server.
	ngnet_rtc_direct__deps: ['$NGNet', 'ngnet_rtc_close'],
	ngnet_rtc_direct: function(addressText, webrtcPort, fingerprintText, connectData) {
		_ngnet_rtc_close();
		var address = UTF8ToString(addressText), fingerprint = UTF8ToString(fingerprintText);
		var R = '';
		var alphabet = 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789';
		crypto.getRandomValues(new Uint8Array(32)).forEach(function(b) { R += alphabet[b % 62]; });
		var mid = '0';
		function munge(sdp) {
			var m = /^a=mid:(.*)$/m.exec(sdp);
			if(m)
				mid = m[1].trim();
			return sdp.replace(/^a=ice-ufrag:.*$/mg, 'a=ice-ufrag:' + R).replace(/^a=ice-pwd:.*$/mg, 'a=ice-pwd:' + R);
		}
		// ICE and DTLS straight to the server: 10 s is plenty
		NGNet.connect(connectData, 10000, function(makeOffer) {
			return makeOffer([], munge).then(function() {
				var ip = address.indexOf(':') >= 0 ? 'IP6' : 'IP4';
				return [
					'v=0', 'o=- 0 0 IN ' + ip + ' ' + address, 's=-', 't=0 0', 'a=ice-lite', 'a=group:BUNDLE ' + mid,
					'm=application ' + webrtcPort + ' UDP/DTLS/SCTP webrtc-datachannel', 'c=IN ' + ip + ' ' + address,
					'a=mid:' + mid, 'a=ice-ufrag:' + R, 'a=ice-pwd:' + R, 'a=fingerprint:' + fingerprint,
					'a=setup:passive', 'a=sctp-port:5000', 'a=max-message-size:262144',
					'a=candidate:1 1 UDP 2113937151 ' + address + ' ' + webrtcPort + ' typ host', 'a=end-of-candidates', '',
				].join('\r\n');
			});
		});
	},

	// a friend's match by its room code and password, with no server of
	// ours in between: the signalling goes through public Nostr relays
	// (Atyha, the page's global `Atyha`), the host's ICE servers come with
	// its reply. The statuses for ngnet_rtc_error: 400 not a code, 401 wrong
	// password, 404 nobody under that code, 503 the host refused (its reason
	// in the text), 504 no answer, -3 no relay could be reached, -2 no
	// WebRTC or no Atyha in this page
	ngnet_rtc_join_code__deps: ['$NGNet', 'ngnet_rtc_close'],
	ngnet_rtc_join_code: function(codeText, passwordText, appText, relaysText, iceList, connectData) {
		_ngnet_rtc_close();
		var code = UTF8ToString(codeText), password = UTF8ToString(passwordText), app = UTF8ToString(appText);
		var relays = UTF8ToString(relaysText).split(/[\s,]+/).filter(function(u) { return u; });
		var fallback = NGNet.iceServers(UTF8ToString(iceList));
		var statuses = {bad_code: 400, wrong_password: 401, no_room: 404, rejected: 503, no_answer: 504, no_relay: -3};
		// the code's 25 s to find the host, then the offer's answer and the
		// connection's handshakes
		NGNet.connect(connectData, 45000, function(makeOffer, c) {
			if(typeof Atyha === 'undefined' || typeof Atyha.join !== 'function') {
				console.warn('webrtc: no Atyha in this page (--pre-js web/atyha.global.js)');
				return Promise.reject({status: -2});
			}
			var abort = new AbortController();
			c.abort = abort;
			var options = {
				app: app,
				code: code,
				password: password,
				signal: abort.signal,
				makeOffer: function(ice) { return makeOffer(ice && ice.length ? ice : fallback); },
			};
			if(relays.length)
				options.bus = Atyha.nostrBus({relays: relays});
			return Atyha.join(options).then(function(joined) {
				return joined.sdp;
			}, function(e) {
				var status = e && statuses[e.code];
				throw {status: status === undefined ? 0 : status, text: e && e.code === 'rejected' ? e.message : ''};
			});
		});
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

	// why it never opened: the statuses of ngnet_rtc_join_code (0 nothing
	// came), the host's text in `text`
	ngnet_rtc_error__deps: ['$NGNet'],
	ngnet_rtc_error: function(text, size) {
		var c = NGNet.rtc;
		if(!c)
			return 0;
		stringToUTF8(c.text || '', text, size);
		return c.status;
	},

});
