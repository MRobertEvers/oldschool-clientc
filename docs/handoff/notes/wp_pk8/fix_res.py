import subprocess
def rd(p):
    s=open(p,newline='').read(); return s.replace('\r\n','\n')
def wr(p,s):
    head=subprocess.check_output(['git','show','HEAD:'+p])
    if b'\r\n' in head: s=s.replace('\n','\r\n')
    open(p,'w',newline='').write(s)
p='src/torirspack/torirspack_main.c'
s=rd(p)
a='''static void
resident_close(void)
{
    if( !g_res.open )
        return;
    if( g_res.server )
    {
        TorirsPack_HeldFree(g_res.held);
        g_res.held = TorirsPack_ServerRelease(g_res.server);
        g_res.server = NULL;
    }
'''
b='''/* The server's types point into the session's layout: its lists are held
 * apart before any session_free of the resident session. */
static void
resident_server_hold(void)
{
    if( !g_res.server )
        return;
    TorirsPack_HeldFree(g_res.held);
    g_res.held = TorirsPack_ServerRelease(g_res.server);
    g_res.server = NULL;
}

static void
resident_close(void)
{
    if( !g_res.open )
        return;
    resident_server_hold();
'''
assert s.count(a)==1
s=s.replace(a,b)
a='''            if( resident )
            {
                session_free(S);
                memset(S, 0, sizeof(*S));
'''
assert s.count(a)==1
s=s.replace(a,a.replace("{\n                session","{\n                resident_server_hold();\n                session"))
wr(p,s)
for p in ('3rd/rscache/tools/cachepack/cp_exact.h','3rd/rscache/tools/cachepack/cp_exact.c'): wr(p,rd(p))
