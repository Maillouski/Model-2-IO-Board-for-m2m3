// Arduino Mega 2560 program of the M2 IO Emulator Board.
//
// No game logic: the Mega reads the switches, the drive board reply and the 3 potentiometers, sends them to the host
// every 1 ms, and copies to its ports the two bytes the host sends back (drive board command, lamps and meters). The
// host keeps all the logic of the 837-10539 I/O board. Protocol: m2io_proto.h and docs/HOST-PROTOCOL.md.
//
// A6 state frame: IN1 carries 10A-12A (Daytona USA Special); the screen jumper JP8 (D36) goes into the BOARD byte. D38
// (PD7) reads 10A; on a board that does not wire it, it reads 1 (internal pull-up), so one program serves all boards.
//
//   arduino-cli compile --fqbn arduino:avr:mega m2io-mega
//   arduino-cli upload  --fqbn arduino:avr:mega -p /dev/ttyACM0 m2io-mega

#include "m2io_proto.h"

using namespace m2io;

static CmdReceiver rx;
static uint32_t last_cmd_ms;
static bool link_up;
static uint8_t seq;
static uint32_t next_us;

static void outputs_safe()
{
	PORTA = DRIVE_NEUTRAL;
	PORTK = LAMPS_OFF;
}

void setup()
{
	// Outputs first: value before direction, so nothing but the safe state ever reaches the pins.
	outputs_safe();
	DDRA = 0xff;               // D22-D29: drive board command (direct wires to J5)
	DDRK = 0xff;               // A8-A15: ULN2803A inputs (U1)

	DDRL = 0x00;               // D42-D49: switches; 4.7 kΩ pull-ups on the board, internal pull-ups as well
	PORTL = 0xff;
	DDRC = 0x00;               // D30-D37: VR4, 11A, 12A, shifter, 16A; D36: screen jumper JP8
	PORTC = 0xff;              // On a board that does not wire one of these pins, the internal pull-up reads it as 1
	DDRD &= ~0x80;             // D38 = PD7: 10A (COURSE SELECT0, Special). Only PD7 is touched: PD0-PD3 are D21-D18.
	PORTD |= 0x80;             // Internal pull-up: on a board where D38 is connected to nothing, 10A reads 1 (idle)
	DDRB = 0x00;               // D50-D53, D10-D13: drive board reply; 10 kΩ pull-ups on the board
	PORTB = 0x00;

	Serial.begin(BAUD);
	next_us = micros();
}

void loop()
{
	while (Serial.available()) {
		if (rx.push(uint8_t(Serial.read()))) {
			Cmd c;
			decode_cmd(rx.frame, c);
			PORTA = c.drive;
			PORTK = c.lamps;
			last_cmd_ms = millis();
			link_up = true;
		}
	}

	// Host silent: never leave a 6 V meter energised or a force command stuck
	if (link_up && millis() - last_cmd_ms > LINK_TIMEOUT_MS) {
		outputs_safe();
		link_up = false;
	}

	uint32_t now = micros();
	if (int32_t(now - next_us) < 0)
		return;
	next_us += 1000;
	if (int32_t(now - next_us) >= 0)   // more than one period late: restart from now
		next_us = now + 1000;

	State s;
	s.seq = seq++;
	const uint8_t pl = PINL;           // the four ports read at the same moment
	const uint8_t pc = PINC;
	const uint8_t pd = PIND;
	s.in0 = pl;
	// IN1 = port C, except bit 1: the I/O board order puts 10A (COURSE SELECT0) there, and D36 (PC1, screen jumper JP8)
	// goes into the BOARD byte. 10A comes from D38 = PD7 (bit 7 of PIND -> bit 1).
	s.in1 = uint8_t((pc & ~IN1_10A) | ((pd >> 6) & IN1_10A));
	// BOARD: bit 0 = screen jumper JP8 (D36, 0 = fitted), bits 1-7 reserved, always 1
	s.board = uint8_t(BOARD_RESERVED | ((pc >> 1) & BOARD_JP8));
#ifdef M2IO_ECRAN_HDMI
	// "Always HDMI screen" variant (-DM2IO_ECRAN_HDMI): bit 0 of BOARD (D36, screen jumper JP8; 0 = fitted = CRT) is
	// reported as 1 (removed), whatever D36 reads. For a board whose D36 reads 0 without a jumper, plugged into an
	// HDMI screen: the host then reports an HDMI screen. Do not put this program on a cabinet that has the CRT.
	s.board |= BOARD_JP8;
#endif
	s.drive_reply = PINB;
	s.analog[0] = uint8_t(analogRead(A0) >> 2);   // 10 bits -> 8 bits, like the MSM6253
	s.analog[1] = uint8_t(analogRead(A1) >> 2);
	s.analog[2] = uint8_t(analogRead(A2) >> 2);

	uint8_t f[STATE_LEN];
	encode_state(s, f);
	if (Serial.availableForWrite() >= STATE_LEN)   // never block the loop on sending
		Serial.write(f, STATE_LEN);
}
