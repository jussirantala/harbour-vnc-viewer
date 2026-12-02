#ifndef DES_H
#define DES_H

#include <cstdint>

// Single-block DES encryption (FIPS 46-3). Used only for the classic VNC password challenge,
// which the protocol defines with DES; it is not a secure cipher by today's standards.
uint64_t desEncryptBlock(uint64_t block, uint64_t key);

// VNC authentication: encrypts the 16-byte server challenge in place with the password
// (first 8 bytes, zero-padded; VNC mirrors the bits of every key byte).
void vncEncryptChallenge(uint8_t challenge[16], const char *password);

#endif
