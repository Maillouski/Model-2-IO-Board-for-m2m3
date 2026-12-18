// Serial protocol between the Arduino Mega of the M2 IO Emulator Board and the host (the computer running the game).
// Documented in docs/HOST-PROTOCOL.md.
//
// Plain C++, no Arduino dependency: shared by the Mega program, the PC test and any host written in C++.
//
// Mega -> host, every 1 ms, 10 bytes:
//   A6, sequence, IN0, IN1, drive board reply, steering, accelerator, brake, BOARD, checksum
// Host -> Mega, on every change and at least once per video frame, 4 bytes:
//   5A, drive board command, lamps, checksum
// Checksum: chosen so that the sum of ALL bytes of the frame (header included) is 0 modulo 256.
//
// Old format (header A5, 9 bytes: the same frame without BOARD, with the screen jumper in bit 1 of IN1), sent by the
// first Mega programs. A host decodes both: StateReceiver accepts A5 and A6 frames, and decode_state() hands back the
// same State for both (see below). The Mega program only ever sends A6.
//
// Raw bytes, in the pin order of the 837-10539 I/O board:
//   IN0 = Mega port L (D49..D42): coin 1, coin 2, TEST, SERVICE, START, VR1, VR2, VR3; active low
//   IN1 = port C (D37..D30) with bit 1 taken from D38 (PD7), active low:
//         bit 0 VR4 (D37), bit 1 course select 0 (10A, D38), bit 2 11A (D35), bit 3 12A (D34),
//         bits 4-6 shifter (D33..D31), bit 7 16A / 4th shifter contact (D30).
//         10A, 11A and 12A are wired on the Special (motion seats) cabinet only; on a twin board D38, D35 and D34 are
//         connected to nothing and read 1 (idle).
//   BOARD = bit 0: screen jumper JP8 (D36 = PC1, 0 = fitted); bits 1-7: reserved, always 1.
//         This is board information, not an I/O board input: the host must NOT give it to the game.
//   drive board reply = port B (D53, D52, D51, D50, D10..D13) = I/O board port E, read
//   drive board command = port A (D22..D29) = I/O board port E, write
//   lamps = port K (A8..A15) = I/O board port F: meter 1, meter 2, START, VR1-VR4, leader
//   steering, accelerator, brake = A0, A1, A2 on 8 bits (like the I/O board's MSM6253)
//
// In the old A5 format the screen jumper (D36) was bit 1 of IN1. decode_state() turns it into the new layout: BOARD
// bit 0 = that bit, and IN1 bit 1 is forced to 1 (course select 0 idle), so the game never sees the jumper.
#pragma once
#include <stdint.h>
#include <string.h>

namespace m2io {

const uint32_t BAUD = 250000;           // exact at 16 MHz (U2X), accepted by the Mega's 16U2 and by a CH340
const uint8_t STATE_HDR = 0xA6;         // Mega -> host
const uint8_t STATE_HDR_V1 = 0xA5;      // Mega -> host, old format (no BOARD byte)
const uint8_t CMD_HDR = 0x5A;           // host -> Mega
const uint8_t STATE_LEN = 10;           // also the size of a buffer able to hold either format
const uint8_t STATE_LEN_V1 = 9;
const uint8_t CMD_LEN = 4;
const uint8_t IN1_10A = 0x02;           // bit 1 of IN1: course select 0 (10A), active low
const uint8_t BOARD_JP8 = 0x01;         // bit 0 of BOARD: screen jumper JP8, 0 = fitted
const uint8_t BOARD_RESERVED = 0xFE;    // bits 1-7 of BOARD: always 1
const uint8_t DRIVE_NEUTRAL = 0x00;     // 0x0X with X & 7 < 5 and X != A: motor off (from the drive board ROM
                                        // EPR-16488A)
const uint8_t LAMPS_OFF = 0x00;
const uint16_t LINK_TIMEOUT_MS = 200;   // no valid frame from the host: neutral command, lamps and meters off

struct State {
	uint8_t seq;
	uint8_t in0;
	uint8_t in1;
	uint8_t drive_reply;
	uint8_t analog[3];   // steering, accelerator, brake
	uint8_t board;       // BOARD; for an old A5 frame, rebuilt by decode_state()
};

struct Cmd {
	uint8_t drive;
	uint8_t lamps;
};

inline uint8_t checksum(const uint8_t *b, uint8_t n)
{
	uint8_t s = 0;
	for (uint8_t i = 0; i < n; i++)
		s += b[i];
	return uint8_t(0x100 - s);
}

inline void encode_state(const State &s, uint8_t out[STATE_LEN])
{
	out[0] = STATE_HDR;
	out[1] = s.seq;
	out[2] = s.in0;
	out[3] = s.in1;
	out[4] = s.drive_reply;
	out[5] = s.analog[0];
	out[6] = s.analog[1];
	out[7] = s.analog[2];
	out[8] = s.board;
	out[9] = checksum(out, STATE_LEN - 1);
}

// Old A5 frame, as the first Mega programs sent it: JP8 in bit 1 of IN1 (s.in1 bit 1 is replaced by s.board bit 0).
// For tests of a host's compatibility with an old program; the Mega program does not use it.
inline void encode_state_v1(const State &s, uint8_t out[STATE_LEN_V1])
{
	out[0] = STATE_HDR_V1;
	out[1] = s.seq;
	out[2] = s.in0;
	out[3] = uint8_t((s.in1 & ~IN1_10A) | ((s.board & BOARD_JP8) << 1));
	out[4] = s.drive_reply;
	out[5] = s.analog[0];
	out[6] = s.analog[1];
	out[7] = s.analog[2];
	out[8] = checksum(out, STATE_LEN_V1 - 1);
}

// f = a frame accepted by StateReceiver (A6, STATE_LEN bytes, or A5, STATE_LEN_V1 bytes: told apart by f[0])
inline void decode_state(const uint8_t *f, State &s)
{
	s.seq = f[1];
	s.in0 = f[2];
	s.in1 = f[3];
	s.drive_reply = f[4];
	s.analog[0] = f[5];
	s.analog[1] = f[6];
	s.analog[2] = f[7];
	if (f[0] == STATE_HDR_V1) {
		s.board = uint8_t(BOARD_RESERVED | ((f[3] >> 1) & BOARD_JP8));
		s.in1 = uint8_t(f[3] | IN1_10A);
	} else {
		s.board = f[8];
	}
}

inline void encode_cmd(const Cmd &c, uint8_t out[CMD_LEN])
{
	out[0] = CMD_HDR;
	out[1] = c.drive;
	out[2] = c.lamps;
	out[3] = checksum(out, CMD_LEN - 1);
}

inline void decode_cmd(const uint8_t f[CMD_LEN], Cmd &c)
{
	c.drive = f[1];
	c.lamps = f[2];
}

// Sliding-window receiver: every byte received shifts the window; a frame is accepted when the window starts with the
// header and its sum is 0. After a lost or damaged byte, it falls back into step by itself.
template <uint8_t N, uint8_t HDR>
struct Receiver {
	uint8_t frame[N];
	uint8_t fill = 0;

	// true when frame[] holds a valid frame (read it before pushing the next byte)
	bool push(uint8_t b)
	{
		if (fill < N) {
			frame[fill++] = b;
		} else {
			memmove(frame, frame + 1, N - 1);
			frame[N - 1] = b;
		}
		if (fill < N || frame[0] != HDR)
			return false;
		uint8_t s = 0;
		for (uint8_t i = 0; i < N; i++)
			s += frame[i];
		if (s != 0)
			return false;
		fill = 0;   // frame consumed: the next one starts from scratch
		return true;
	}
};

// Same window for the state frames, in both formats: the last STATE_LEN bytes are checked as an A6 frame, the last
// STATE_LEN_V1 bytes as an old A5 frame. When push() returns true, frame[] holds the accepted frame (len bytes, header
// first) for decode_state(). An A6 frame can never be taken for an A5 one: its last 9 bytes sum to 0x5A.
struct StateReceiver {
	uint8_t frame[STATE_LEN];
	uint8_t len = 0;       // length of the frame just accepted: STATE_LEN or STATE_LEN_V1
	uint8_t fill = 0;

	// true when frame[] holds a valid frame (read it before pushing the next byte)
	bool push(uint8_t b)
	{
		if (fill < STATE_LEN) {
			frame[fill++] = b;
		} else {
			memmove(frame, frame + 1, STATE_LEN - 1);
			frame[STATE_LEN - 1] = b;
		}
		if (fill == STATE_LEN && frame[0] == STATE_HDR && sum(frame, STATE_LEN) == 0) {
			len = STATE_LEN;
			fill = 0;
			return true;
		}
		if (fill >= STATE_LEN_V1 && frame[fill - STATE_LEN_V1] == STATE_HDR_V1
		    && sum(frame + fill - STATE_LEN_V1, STATE_LEN_V1) == 0) {
			memmove(frame, frame + fill - STATE_LEN_V1, STATE_LEN_V1);   // header first, as for an A6 frame
			len = STATE_LEN_V1;
			fill = 0;
			return true;
		}
		return false;
	}

private:
	static uint8_t sum(const uint8_t *b, uint8_t n)
	{
		uint8_t s = 0;
		for (uint8_t i = 0; i < n; i++)
			s += b[i];
		return s;
	}
};

typedef Receiver<CMD_LEN, CMD_HDR> CmdReceiver;

} // namespace m2io
