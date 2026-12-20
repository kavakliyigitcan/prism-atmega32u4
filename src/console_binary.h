#pragma once
#include <stdint.h>

namespace binaryConsole {
constexpr uint8_t Request = 0xA5, Reply = 0x5A;
constexpr uint8_t MaxPayload = 10;
enum Opcode : uint8_t { Version = 1, Status, Auto, Predict, Feed };
enum Result : uint8_t { Ok, BadArguments, AutoRunning, UnknownOpcode, BadChecksum };

class Parser {
  uint8_t state = 0, opcode = 0, len = 0, count = 0;
  uint8_t data[MaxPayload] = {};
  uint16_t crc = 0xFFFF;
  uint32_t lastByte = 0;
public:
  // Both callbacks take the opcode and a validated payload, or just an error code.
  template<class Crc, class Dispatch, class Error>
  void feed(uint8_t byte, uint32_t now, Crc update, Dispatch dispatch, Error error) {
    // Unsigned arithmetic also handles the micros() counter rolling over.
    if (now - lastByte >= 250000UL) state = 0;
    lastByte = now;
    switch (state) {
    case 0:
      if (byte == Request) state = 1;
      break;
    case 1:
      opcode = byte; crc = update(0xFFFF, byte); state = 2; break;
    case 2:
      len = byte; count = 0;
      if (len > MaxPayload) { state = byte == Request ? 1 : 0; break; }
      crc = update(crc, byte); state = len ? 3 : 4; break;
    case 3:
      data[count++] = byte; crc = update(crc, byte);
      if (count == len) state = 4;
      break;
    case 4:
      state = byte == static_cast<uint8_t>(crc) ? 5 : 6; break;
    default:
      if (state == 5 && byte == static_cast<uint8_t>(crc >> 8)) dispatch(opcode, data, len);
      else error(opcode, BadChecksum);
      state = 0;
      break;
    }
  }
};
}
