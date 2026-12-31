/* netlink.c: Linux's Wi-Fi messages without the socket */
#pragma once
#include <linux/netdevice.h>
#include <net/netlink.h>
struct sk_buff *nl_new(u8 cmd, struct net_device *d);
int nl_do(struct sk_buff *s);
void nl_listen(void (*fn)(u8 cmd, struct nlattr **attrs));
void nl_flush(void);
/* ../net/netdev.c */
struct net_device *graft_net_device(void *kpi);
void *graft_net_host(struct net_device *d);
void *graft_net_card(struct net_device *d);
void graft_net_xmit(void *kpi, struct sk_buff *s);  /* a finished Ethernet frame, from ourselves */
void graft_net_link_again(void *kpi);               /* graft_net_usable() may have changed its mind */
/* join.c, called by netdev.c */
bool graft_net_filter(void *kpi, struct sk_buff *s);
bool graft_net_usable(void *kpi);
void graft_net_opened(void *kpi);
void graft_net_closing(void *kpi);
