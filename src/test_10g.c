// SPDX-License-Identifier: GPL-2.0-or-later
// Host-only stand-ins for the MAC, PHY and clock. Exercise actual driver code.
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
typedef unsigned long ulong;
typedef unsigned short u16;
struct airoha_eth {u16 gdm4_link_speed;};
struct udevice {struct airoha_eth eth;};
static unsigned int mock_time, trained, synced, mode, rate;
static bool copper, pcs, rx, mdio_error;
#define RTL8261_PHY_SPEED_10000M 10000
#define RTL8261_PHY5_ADDR 5
#define dev_get_priv(d) (&(d)->eth)
#define get_timer(x) mock_time
#define airoha_recovery_accept_gdm4_rx() (mode!=1)
#define airoha_recovery_dual_service_enabled() (mode==0)
#define airoha_recovery_port_is_10g() (mode==4)
#define airoha_gdm4_ensure_ready(eth) (trained++)
#define airoha_recovery_set_default_fport(eth,p) ((void)(eth))
#define airoha_gdm4_update_cpu_path(eth) ((void)(eth))
#define airoha_eth_gdm4_sync_rtl8261(eth) (synced++)
#define airoha_usxgmii_link_up(eth) pcs
#define airoha_eth_gdm4_have_rx_signal(eth) rx
#define airoha_rtl8261_link_state_get(eth,phy,up,a,speed,b,c) \
 (assert((phy)==5),*(up)=copper,*(speed)=rate,mdio_error)
#include "driver_parts.h"
static void tick(struct udevice *d) { mock_time+=1000; airoha_recovery_poll_link(d); }
int main(void)
{
 struct udevice d={0};
 airoha_gdm4_recovery_prime(&d.eth);
 assert(trained==1); // direct 10G, no prior received frames
 tick(&d); assert(trained==1 && !synced);
 copper=true; rate=10000; tick(&d); assert(trained==2 && synced==1);
 mock_time+=999; airoha_recovery_poll_link(&d); assert(trained==2);
 rx=pcs=true; tick(&d); assert(trained==2 && synced==1);
 rate=2500; tick(&d); assert(synced==2);
 rx=false; tick(&d); assert(trained==3);
 mdio_error=true; tick(&d); assert(trained==3);
 mdio_error=false; mode=1; airoha_gdm4_recovery_prime(&d.eth);
 tick(&d); assert(trained==3);
 mode=4; airoha_gdm4_recovery_prime(&d.eth); assert(trained==4);
 puts("PASS GDM4 auto/forced, link polling, renegotiation, RX loss, MDIO error and 1G isolation");
}
