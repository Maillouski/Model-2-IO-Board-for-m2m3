// PC test of the Mega program (m2io-mega.ino) and of the protocol (m2io_proto.h), without a Mega.
// The .ino is compiled as is against a minimal Arduino imitation: ports, Serial, millis/micros, analogRead.
//
//   c++ -std=c++17 -Wall -Wextra -O1 -o host_test host_test.cpp && ./host_test [file.bin]
// With a file: writes a Mega -> host test stream to it (to check the Python decoder of tools/m2io_console.py).

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>

// ---- Arduino imitation ----
static uint8_t PORTA, DDRA, PORTK, DDRK, PORTL, DDRL, PORTC, DDRC, PORTB, DDRB, PORTD, DDRD;
static uint8_t PINL = 0xff, PINC = 0xff, PINB = 0xff, PIND = 0xff;
static uint32_t sim_us;
static uint16_t adc[3] = { 512, 128, 1023 };
enum { A0 = 54, A1, A2 };
static uint32_t micros() { return sim_us; }
static uint32_t millis() { return sim_us / 1000; }
static int analogRead(int pin) { sim_us += 112; return adc[pin - A0]; }   // duration of a conversion at 125 kHz

struct FakeSerial {
	std::deque<uint8_t> rx;
	std::vector<uint8_t> tx;
	uint32_t baud = 0;
	void begin(uint32_t b) { baud = b; }
	int available() { return int(rx.size()); }
	int read() { int b = rx.front(); rx.pop_front(); return b; }
	int availableForWrite() { return 63; }
	size_t write(const uint8_t *b, size_t n) { tx.insert(tx.end(), b, b + n); return n; }
} Serial;

#include "../m2io-mega/m2io-mega.ino"

// ---- test tools ----
static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static void run_us(uint32_t us)
{
	uint32_t end = sim_us + us;
	while (int32_t(sim_us - end) < 0) {
		loop();
		sim_us += 20;   // cost of an empty loop pass (order of magnitude)
	}
}

static void send_cmd(uint8_t drive, uint8_t lamps)
{
	uint8_t f[CMD_LEN];
	encode_cmd(Cmd{ drive, lamps }, f);
	Serial.rx.insert(Serial.rx.end(), f, f + CMD_LEN);
}

static std::vector<State> decode_tx()
{
	std::vector<State> out;
	StateReceiver r;
	for (uint8_t b : Serial.tx)
		if (r.push(b)) {
			State s;
			decode_state(r.frame, s);
			out.push_back(s);
		}
	return out;
}

// Sets the three input ports, lets a few frames go by, returns the Mega's last raw frame (10 bytes) and empties the
// transmit buffer.
static std::vector<uint8_t> frame_for(uint8_t pl, uint8_t pc, uint8_t pd)
{
	PINL = pl;
	PINC = pc;
	PIND = pd;
	run_us(3000);
	std::vector<uint8_t> f(Serial.tx.end() - STATE_LEN, Serial.tx.end());
	Serial.tx.clear();
	return f;
}

int main(int argc, char **argv)
{
	// 1. Start-up: outputs in the safe state, inputs with pull-ups
	DDRD = 0x8c;    // PORTD also serves other pins (D18-D21: serial, I2C): the program only touches PD7
	PORTD = 0x05;
	setup();
	CHECK(Serial.baud == 250000);
	CHECK(DDRA == 0xff && PORTA == 0x00);
	CHECK(DDRK == 0xff && PORTK == 0x00);
	CHECK(DDRL == 0x00 && PORTL == 0xff);
	CHECK(DDRC == 0x00 && PORTC == 0xff);
	CHECK(DDRB == 0x00 && PORTB == 0x00);
	CHECK(DDRD == 0x0c && PORTD == 0x85);   // D38 = PD7 only: input (DDRD 8c -> 0c) with pull-up (PORTD 05 -> 85)

	// 2. One frame per ms, content = raw ports and 8-bit ADC
	PINL = 0xfe;   // coin 1 pressed
	PINC = 0xbf;   // shifter, bit 6 at 0
	PINB = 0x5a;
	run_us(100000);
	std::vector<State> st = decode_tx();
	printf("frames in 100 ms: %zu\n", st.size());
	CHECK(st.size() >= 99 && st.size() <= 101);
	CHECK(Serial.tx.size() == st.size() * STATE_LEN);   // no extra byte
	CHECK(STATE_LEN == 10 && STATE_HDR == 0xA6 && STATE_LEN_V1 == 9 && STATE_HDR_V1 == 0xA5);
	bool seq_ok = true;
	for (size_t i = 1; i < st.size(); i++)
		seq_ok &= uint8_t(st[i].seq) == uint8_t(st[i - 1].seq + 1);
	CHECK(seq_ok);
	CHECK(st.back().in0 == 0xfe && st.back().in1 == 0xbf && st.back().drive_reply == 0x5a);
	CHECK(st.back().analog[0] == 128 && st.back().analog[1] == 32 && st.back().analog[2] == 255);
	CHECK(st.back().board == 0xff);                     // jumper JP8 removed (D36 at 1), reserved bits at 1
	{
		// byte order on the wire: A6, seq, IN0, IN1, reply, steering, accelerator, brake, BOARD, checksum
		const uint8_t *w = &Serial.tx[Serial.tx.size() - STATE_LEN];
		CHECK(w[0] == 0xA6 && w[2] == 0xfe && w[3] == 0xbf && w[4] == 0x5a && w[5] == 128 && w[6] == 32
		      && w[7] == 255 && w[8] == 0xff);
		uint8_t sum = 0;
		for (int i = 0; i < STATE_LEN; i++)
			sum += w[i];
		CHECK(sum == 0);
	}
	Serial.tx.clear();

	// 2b. Screen jumper JP8 (D36 = PC1): no longer goes through IN1 but through bit 0 of BOARD (0 = fitted);
	// with -DM2IO_ECRAN_HDMI, BOARD always reports "removed". IN1 does not change.
	{
		std::vector<uint8_t> w = frame_for(0xff, 0xbd, 0xff);   // D36 at 0
		CHECK(w[3] == 0xbf);                                    // bit 1 of IN1 comes from D38 (1 here), no longer from D36
#ifdef M2IO_ECRAN_HDMI
		CHECK(w[8] == 0xff);
#else
		CHECK(w[8] == 0xfe);
#endif
		w = frame_for(0xff, 0xff, 0xff);                        // D36 at 1
		CHECK(w[3] == 0xff && w[8] == 0xff);
	}

	// 2c. 10A = D38 (PD7) -> bit 1 of IN1, active low; D36 is no longer there; BOARD does not change
	{
		std::vector<uint8_t> w = frame_for(0xff, 0xff, 0x7f);   // D38 at 0 (PD7), PD0-PD6 at 1
		CHECK(w[3] == 0xfd && w[8] == 0xff);
		w = frame_for(0xff, 0xfd, 0x7f);                        // D38 and D36 at 0
		CHECK(w[3] == 0xfd);
#ifdef M2IO_ECRAN_HDMI
		CHECK(w[8] == 0xff);
#else
		CHECK(w[8] == 0xfe);
#endif
		w = frame_for(0xff, 0xff, 0x80);                        // PD7 at 1, PD0-PD6 at 0: no effect
		CHECK(w[3] == 0xff && w[8] == 0xff);
		w = frame_for(0xff, 0xfd, 0x00);                        // PD7 at 0, D36 at 0
		CHECK(w[3] == 0xfd);
		w = frame_for(0xff, 0xff, 0xff);
	}

	// 2d. All values of PINC with D38 at 0 then at 1: IN1 = PINC except bit 1 (= PD7), BOARD = 1111 111 + PC1
	{
		bool ok = true;
		for (int pc = 0; pc < 256; pc++)
			for (uint8_t pd : { uint8_t(0x00), uint8_t(0x7f), uint8_t(0x80), uint8_t(0xff) }) {
				std::vector<uint8_t> w = frame_for(0xff, uint8_t(pc), pd);
				uint8_t in1 = uint8_t((pc & 0xfd) | ((pd & 0x80) ? 0x02 : 0x00));
				uint8_t board = uint8_t(0xfe | ((pc >> 1) & 1));
#ifdef M2IO_ECRAN_HDMI
				board = 0xff;
#endif
				ok &= w[3] == in1 && w[8] == board;
			}
		CHECK(ok);
		frame_for(0xff, 0xff, 0xff);
		PINC = 0xbf;   // the rest of the test starts from the same input as before
		run_us(5000);
		Serial.tx.clear();
	}

	// 3. Host commands applied; damaged or shifted frames ignored, resynchronises by itself
	send_cmd(0x3a, 0x84);
	run_us(2000);
	CHECK(PORTA == 0x3a && PORTK == 0x84);
	uint8_t bad[CMD_LEN];
	encode_cmd(Cmd{ 0x55, 0xff }, bad);
	bad[2] ^= 0x10;                                   // one damaged bit
	Serial.rx.insert(Serial.rx.end(), { 0x00, 0x5a, 0x12 });   // junk, including a false header
	Serial.rx.insert(Serial.rx.end(), bad, bad + CMD_LEN);
	run_us(2000);
	CHECK(PORTA == 0x3a && PORTK == 0x84);
	send_cmd(0x60, 0x04);
	run_us(2000);
	CHECK(PORTA == 0x60 && PORTK == 0x04);

	// 4. Frame received byte by byte over several loop passes
	uint8_t f[CMD_LEN];
	encode_cmd(Cmd{ 0x27, 0x10 }, f);
	for (uint8_t b : f) {
		Serial.rx.push_back(b);
		run_us(300);
	}
	CHECK(PORTA == 0x27 && PORTK == 0x10);

	// 5. Watchdog: the host sends every 17 ms -> nothing moves; it goes silent -> safe state after 200 ms
	for (int i = 0; i < 30; i++) {
		send_cmd(0x52, 0x01);
		run_us(17400);
	}
	CHECK(PORTA == 0x52 && PORTK == 0x01);
	run_us(210000);                                   // ~227 ms since the last frame
	CHECK(PORTA == DRIVE_NEUTRAL && PORTK == LAMPS_OFF);
	send_cmd(0x52, 0x01);                             // the link comes back
	run_us(2000);
	CHECK(PORTA == 0x52 && PORTK == 0x01);

	// 5b. Exact watchdog threshold: still active at 195 ms, cut at 205 ms
	send_cmd(0x11, 0x22);
	run_us(1000);
	run_us(194000);
	CHECK(PORTA == 0x11 && PORTK == 0x22);
	run_us(10000);
	CHECK(PORTA == DRIVE_NEUTRAL && PORTK == LAMPS_OFF);

	// 6. Protocol only: random stream of A6 and A5 (old format) frames mixed together, slipped into junk; all of them
	// found, with the right format and the same bytes once decoded
	srand(12345);
	std::vector<uint8_t> stream;
	std::vector<State> want;
	std::vector<uint8_t> want_len;
	for (int i = 0; i < 20000; i++) {
		int junk = rand() % 4;
		for (int j = 0; j < junk; j++)
			stream.push_back(uint8_t(rand() & 0x7f));   // junk without 0xA5 or 0xA6 (bit 7 at 0)
		State s{ uint8_t(i), uint8_t(rand()), uint8_t(rand()), uint8_t(rand()),
			{ uint8_t(rand()), uint8_t(rand()), uint8_t(rand()) }, uint8_t(rand()) };
		uint8_t g[STATE_LEN];
		State w = s;
		if (rand() % 3 == 0) {
			// old format: bit 1 of IN1 carries JP8 (bit 0 of s.board); at the decoder's output, 10A is at 1 and
			// BOARD = 1111 111 + JP8 (written here from the rule, not with the decoder)
			encode_state_v1(s, g);
			stream.insert(stream.end(), g, g + STATE_LEN_V1);
			w.in1 = s.in1 | 0x02;
			w.board = uint8_t(0xfe | (s.board & 1));
			want_len.push_back(STATE_LEN_V1);
		} else {
			encode_state(s, g);
			stream.insert(stream.end(), g, g + STATE_LEN);
			want_len.push_back(STATE_LEN);
		}
		want.push_back(w);
	}
	StateReceiver r;
	size_t found = 0, match = 0;
	for (uint8_t b : stream)
		if (r.push(b)) {
			State s;
			decode_state(r.frame, s);
			if (found < want.size() && r.len == want_len[found] && s.seq == want[found].seq && s.in0 == want[found].in0
			    && s.in1 == want[found].in1 && s.drive_reply == want[found].drive_reply
			    && s.analog[0] == want[found].analog[0] && s.analog[1] == want[found].analog[1]
			    && s.analog[2] == want[found].analog[2] && s.board == want[found].board)
				match++;
			found++;
		}
	printf("random stream (A6 and A5 mixed): %zu frames sent, %zu received, %zu identical\n", want.size(), found, match);
	CHECK(found == want.size() && match == want.size());

	// 7. Hand-written bytes (not produced by the code under test)
	{
		// A6: seq 7, IN0 FE, IN1 8E, reply FF, steering 80, accel 20, brake 20, BOARD FE (JP8 fitted), checksum 0A
		const uint8_t a6[10] = { 0xA6, 0x07, 0xFE, 0x8E, 0xFF, 0x80, 0x20, 0x20, 0xFE, 0x0A };
		StateReceiver q;
		bool got = false;
		for (uint8_t b : a6)
			got = q.push(b);
		State s;
		decode_state(q.frame, s);
		CHECK(got && q.len == 10 && s.seq == 7 && s.in0 == 0xFE && s.in1 == 0x8E && s.drive_reply == 0xFF
		      && s.analog[0] == 0x80 && s.analog[1] == 0x20 && s.analog[2] == 0x20 && s.board == 0xFE);

		// A5 (old format): same content; IN1 8E has its bit 1 at 1: JP8 removed -> BOARD FF, IN1 unchanged
		const uint8_t a5r[9] = { 0xA5, 0x07, 0xFE, 0x8E, 0xFF, 0x80, 0x20, 0x20, 0x09 };
		got = false;
		for (uint8_t b : a5r)
			got = q.push(b);
		decode_state(q.frame, s);
		CHECK(got && q.len == 9 && s.seq == 7 && s.in0 == 0xFE && s.in1 == 0x8E && s.board == 0xFF && s.analog[2] == 0x20);

		// A5 with JP8 fitted (bit 1 of IN1 at 0): IN1 8C -> 10A forced to 1 (8E), BOARD FE
		const uint8_t a5p[9] = { 0xA5, 0x08, 0xEF, 0x8C, 0x3C, 0x01, 0xFE, 0x99, 0x00 };
		uint8_t sum = 0;
		for (int i = 0; i < 8; i++)
			sum += a5p[i];
		uint8_t a5p_ok[9];
		memcpy(a5p_ok, a5p, 8);
		a5p_ok[8] = uint8_t(0x100 - sum);
		got = false;
		for (uint8_t b : a5p_ok)
			got = q.push(b);
		decode_state(q.frame, s);
		CHECK(got && q.len == 9 && s.seq == 8 && s.in0 == 0xEF && s.in1 == 0x8E && s.board == 0xFE
		      && s.drive_reply == 0x3C && s.analog[0] == 0x01 && s.analog[1] == 0xFE && s.analog[2] == 0x99);
	}

	// 8. An A6 is never taken for an A5, whatever the counter (A5 included); an A5 never for an A6
	{
		bool ok = true;
		for (int seq = 0; seq < 256 && ok; seq++) {
			StateReceiver q;
			State s{ uint8_t(seq), 0xA5, 0xA5, 0xA5, { 0xA5, 0xA6, 0xA5 }, 0xA5 };
			uint8_t g[STATE_LEN];
			encode_state(s, g);
			int n = 0;
			for (uint8_t b : g)
				if (q.push(b)) {
					n++;
					ok &= q.len == STATE_LEN;
				}
			encode_state_v1(s, g);
			for (int i = 0; i < STATE_LEN_V1; i++)
				if (q.push(g[i])) {
					n++;
					ok &= q.len == STATE_LEN_V1;
				}
			ok &= n == 2;
		}
		CHECK(ok);
	}

	// 9. Damaged or truncated frame: nothing accepted; the next frame is found
	{
		State s{ 1, 0x11, 0x22, 0x33, { 0x44, 0x55, 0x66 }, 0xff };
		uint8_t g[STATE_LEN], h[STATE_LEN];
		encode_state(s, g);
		s.seq = 2;
		encode_state(s, h);
		StateReceiver q;
		int n = 0;
		for (int i = 0; i < STATE_LEN - 1; i++)             // frame truncated of its checksum: nothing
			n += q.push(g[i]);
		g[3] ^= 0x01;                                       // then a whole frame with a damaged bit: nothing either
		for (int i = 0; i < STATE_LEN; i++)
			n += q.push(g[i]);
		CHECK(n == 0);
		for (int i = 0; i < STATE_LEN; i++)
			n += q.push(h[i]);
		State d;
		decode_state(q.frame, d);
		CHECK(n == 1 && q.len == STATE_LEN && d.seq == 2);
	}

	if (argc > 1) {
		FILE *o = fopen(argv[1], "wb");
		std::vector<uint8_t> v = { 0x13, 0xa5, 0xa6, 0x00 };   // junk in front, including false headers
		uint8_t g[STATE_LEN];
		// A6: IN1 8E (10A at 1, 11A-12A at 1), BOARD FE (JP8 fitted)
		encode_state(State{ 7, 0xfe, 0x8e, 0xff, { 0x80, 0x20, 0x20 }, 0xfe }, g);
		v.insert(v.end(), g, g + STATE_LEN);
		// A6: 10A at 0 (IN1 bit 1), 11A at 0 (bit 2), JP8 removed
		encode_state(State{ 8, 0xef, 0xb9, 0x3c, { 0x01, 0xfe, 0x99 }, 0xff }, g);
		v.insert(v.end(), g, g + STATE_LEN);
		// A5 (old format): JP8 fitted (bit 1 of IN1 at 0)
		encode_state_v1(State{ 9, 0xff, 0x8c, 0xff, { 0x10, 0x20, 0x30 }, 0xfe }, g);
		v.insert(v.end(), g, g + STATE_LEN_V1);
		fwrite(v.data(), 1, v.size(), o);
		fclose(o);
	}

	printf(failures ? "%d FAILURE(S)\n" : "all pass\n", failures);
	return failures != 0;
}
