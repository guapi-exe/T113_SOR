/* Only the discovery-only WDEV of a positively identified AIC8800 build.
 * Each request has its own unicast socket. No interface is created/deleted,
 * no IFINDEX is accepted as a target and no raw cancellation of a ROC. */
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>

typedef struct {
    uint64_t id;
    uint32_t phy;
    unsigned char mac[6];
} WfdRadio;

typedef struct {
    struct nlmsghdr h;
    struct genlmsghdr g;
    unsigned char attr[32];
} WfdPacket;

static const void *wfd_attr(const struct nlmsghdr *h,int kind,unsigned bytes){
    size_t left=h->nlmsg_len;
    const size_t header=NLMSG_HDRLEN+GENL_HDRLEN;
    if(left<header)return NULL;
    left-=header;
    const unsigned char *p=(const unsigned char *)h+header;
    while(left>=NLA_HDRLEN){
        const struct nlattr *a=(const struct nlattr *)p;
        if(a->nla_len<NLA_HDRLEN||a->nla_len>left)return NULL;
        if((a->nla_type&NLA_TYPE_MASK)==kind)
            return a->nla_len==NLA_HDRLEN+bytes?p+NLA_HDRLEN:NULL;
        unsigned step=NLA_ALIGN(a->nla_len);
        if(step>left)break;
        left-=step;p+=step;
    }
    return NULL;
}
/* A dump must describe exactly one managed wlan0 and exactly one non-netdev
 * P2P device on this phy. Reject clients, groups, extra interfaces and partial
 * dumps, even if their creation has not yet reached the supplicant. */
static int wfd_pair(const struct nlmsghdr *h,const WfdRadio *r,int *seen){
    uint32_t phy,type;
    const void *p=wfd_attr(h,NL80211_ATTR_WIPHY,sizeof phy);if(!p)return 0;
    memcpy(&phy,p,sizeof phy);if(phy!=r->phy)return 1;
    p=wfd_attr(h,NL80211_ATTR_IFTYPE,sizeof type);if(!p)return 0;
    memcpy(&type,p,sizeof type);
    if(type==NL80211_IFTYPE_STATION){
        p=wfd_attr(h,NL80211_ATTR_IFNAME,sizeof "wlan0");
        if((*seen&1)||!p||memcmp(p,"wlan0",sizeof "wlan0"))return 0;
        *seen|=1;return 1;
    }
    if(type!=NL80211_IFTYPE_P2P_DEVICE||(*seen&2)||wfd_attr(h,NL80211_ATTR_IFINDEX,4))return 0;
    p=wfd_attr(h,NL80211_ATTR_WDEV,sizeof r->id);
    if(!p||memcmp(p,&r->id,sizeof r->id))return 0;
    p=wfd_attr(h,NL80211_ATTR_MAC,sizeof r->mac);
    if(!p||memcmp(p,r->mac,sizeof r->mac))return 0;
    *seen|=2;return 1;
}

static int wfd_nl_send(int fd,int family,int cmd,const WfdRadio *r){
    WfdPacket m={0};
    const struct sockaddr_nl kernel={.nl_family=AF_NETLINK};
    m.h.nlmsg_type=family;m.h.nlmsg_flags=NLM_F_REQUEST;
    m.h.nlmsg_seq=1;m.h.nlmsg_len=NLMSG_HDRLEN+GENL_HDRLEN;m.g.cmd=cmd;m.g.version=1;
    if(family!=GENL_ID_CTRL&&cmd==NL80211_CMD_GET_INTERFACE)m.h.nlmsg_flags|=NLM_F_DUMP;
    else{
        struct nlattr *a=(struct nlattr *)m.attr;
        if(family==GENL_ID_CTRL){
            a->nla_type=CTRL_ATTR_FAMILY_NAME;a->nla_len=NLA_HDRLEN+sizeof "nl80211";
            memcpy(m.attr+NLA_HDRLEN,"nl80211",sizeof "nl80211");
        }else{
            if(!r||!r->id||(cmd!=NL80211_CMD_START_P2P_DEVICE&&cmd!=NL80211_CMD_STOP_P2P_DEVICE))return 0;
            m.h.nlmsg_flags|=NLM_F_ACK;
            a->nla_type=NL80211_ATTR_WDEV;a->nla_len=NLA_HDRLEN+sizeof r->id;
            memcpy(m.attr+NLA_HDRLEN,&r->id,sizeof r->id);
        }
        m.h.nlmsg_len+=NLA_ALIGN(a->nla_len);
    }
    return sendto(fd,&m,m.h.nlmsg_len,0,(const void *)&kernel,sizeof kernel)==(ssize_t)m.h.nlmsg_len;
}
/* Return nl80211's family number, a validated two-interface dump, or ACK.
 * A negative result means a kernel error. Zero means unknown/timeout. */
static int wfd_nl_receive(int fd,int family,int cmd,const WfdRadio *r){
    int seen=0,dump=family!=GENL_ID_CTRL&&cmd==NL80211_CMD_GET_INTERFACE;
    union {struct nlmsghdr h;unsigned char data[16384];} block;
    for(int i=0;i<12;i++){
        struct pollfd ready={fd,POLLIN,0};
        if(poll(&ready,1,170)!=1||!(ready.revents&POLLIN))return 0;
        struct sockaddr_nl from={0};socklen_t size=sizeof from;
        int n=recvfrom(fd,block.data,sizeof block,MSG_TRUNC,(void *)&from,&size);
        if(n<=0||n>(int)sizeof block||size!=sizeof from||from.nl_pid||from.nl_groups||from.nl_family!=AF_NETLINK)return 0;
        for(struct nlmsghdr *h=&block.h;NLMSG_OK(h,n);h=NLMSG_NEXT(h,n)){
            if(h->nlmsg_seq!=1||(h->nlmsg_flags&NLM_F_DUMP_INTR))return 0;
            if(h->nlmsg_type==NLMSG_ERROR){
                int err;if(h->nlmsg_len<NLMSG_LENGTH(sizeof err))return 0;
                memcpy(&err,NLMSG_DATA(h),sizeof err);
                return err<0?err:!err&&!dump&&family!=GENL_ID_CTRL;
            }
            if(h->nlmsg_type==NLMSG_DONE){
                int err=0;
                if(h->nlmsg_len>=NLMSG_LENGTH(sizeof err))memcpy(&err,NLMSG_DATA(h),sizeof err);
                return dump&&!err&&seen==3;
            }
            if(h->nlmsg_type!=family||h->nlmsg_len<NLMSG_LENGTH(GENL_HDRLEN))return 0;
            const struct genlmsghdr *g=NLMSG_DATA(h);
            if(family==GENL_ID_CTRL){
                uint16_t id;const void *p=wfd_attr(h,CTRL_ATTR_FAMILY_ID,sizeof id);
                if(g->cmd!=CTRL_CMD_NEWFAMILY||!p)return 0;
                memcpy(&id,p,sizeof id);return id>GENL_ID_CTRL?id:0;
            }
            if(!dump||g->cmd!=NL80211_CMD_NEW_INTERFACE||!wfd_pair(h,r,&seen))return 0;
        }
        if(n)return 0;
    }
    return 0;
}
static int wfd_nl(int family,int cmd,const WfdRadio *r){
    int fd=socket(AF_NETLINK,SOCK_RAW|SOCK_NONBLOCK|SOCK_CLOEXEC,NETLINK_GENERIC);
    if(fd<0)return 0;
    int rc=wfd_nl_send(fd,family,cmd,r)?wfd_nl_receive(fd,family,cmd,r):0;
    close(fd);return rc;
}
