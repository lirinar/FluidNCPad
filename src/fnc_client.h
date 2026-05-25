#pragma once
/**
 * fnc_client.h — WebSocket client for FluidNC
 *
 * Integrates GrblParserC to parse responses (ok/error/state/…).
 * Circular command buffer (QUEUE_SIZE=4): commands accumulate when
 * an ack is pending.  show_ok()/show_error() drain the queue.
 *
 * fncClientUpdate() must be called from loop().
 * fncClientRequestReconfigure() is thread-safe (deferred).
 *
 * fncClientState() returns the current FluidNC state as parsed
 * by GrblParserC — consumed by pad_controller to drive the LED.
 */

#include <Arduino.h>
#include "common_types.h"   // FncState

void     fncClientInit();
void     fncClientUpdate();                                 // call from loop()
bool     fncClientConnected();
FncState fncClientState();                                  // current FluidNC state

void     fncClientSend(const String& cmd);                  // ONCE : queues or sends immediately (TEXT + \n)
void     fncClientRealtime(uint8_t byte);                   // realtime : BINARY 1 byte, no ack
void     fncClientJogStep(char axis, int8_t dir,            // STEP : $J= with count coalescing
                          float step, uint32_t feed);
bool     fncClientJogCont(char axis, int8_t dir,            // CONT : $J= large distance
                          uint32_t feed);                   //        false if ack pending
void     fncClientRequestReconfigure(const String& host, uint16_t port); // thread-safe, deferred
