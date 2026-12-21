/* net/inet_glue.h -- the TCP/UDP engine (inet.h) on CareOS: its lock is
 * interrupts off, its clock timer_ms(), its wire the network stack of net.c. */
#ifndef CAREOS_INET_GLUE_H
#define CAREOS_INET_GLUE_H
#include "kernel.h"
#include "inet.h"

void inet_glue_init(void);
void inet_address(u32 nic_ip);          /* the adapter's address changed; 0 = none */
bool inet_from_wire(u32 src, u32 dst, u8 proto, const u8 *seg, u32 len);   /* false: not the engine's */
void inet_pump_loop(void);              /* carry loopback segments until there are none */
void inet_pump_wire(void);              /* send what is due; the network lock is held */
void inet_pump_reset(void);             /* the task that was sending is gone */
bool inet_wire_busy(void);              /* somebody has an endpoint on the network */
extern bool net_arp_lossy;
void net_arp_flush(void);               /* selftest: forget all neighbours (net.c) */
u32  inet_settle(void);                 /* selftest: ends TIME_WAIT early; how many endpoints are left */
void inet_kick(bool wire);              /* after a call that may have something to send */
#endif
