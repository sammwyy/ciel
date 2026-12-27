#include <ciel/net/ethernet.h>

static const ethernet_backend_t *active;

void ethernet_attach(const ethernet_backend_t *backend) { active = backend; }
bool ethernet_available(void) { return active && active->available(); }
const uint8_t *ethernet_mac(void) { return active ? active->mac() : NULL; }
bool ethernet_send(const void *p, size_t n) { return active && active->send(p, n); }
size_t ethernet_receive(void *p, size_t n) { return active ? active->receive(p, n) : 0; }
