#include <ciel/e1000.h>

#ifndef CIEL_BUILTIN_NIC
static const ethernet_backend_t *active;

void ethernet_attach(const ethernet_backend_t *backend) { active = backend; }
bool e1000_available(void) { return active && active->available(); }
const uint8_t *e1000_mac(void) { return active ? active->mac() : NULL; }
bool e1000_send(const void *p, size_t n) { return active && active->send(p, n); }
size_t e1000_receive(void *p, size_t n) { return active ? active->receive(p, n) : 0; }
#endif
