# site.py <port> <site dir> <recordings dir>: /<arm>/<file> from <site>/arms/<arm>/, else <site>/common/;
# /rec/<N>.bin is <recordings>/idx<N>.bin. Cross-origin isolated, so performance.now() steps by 5 us.
import http.server, os, sys, urllib.parse
R=sys.argv[2]
REC=sys.argv[3]
T={'.html':'text/html; charset=utf-8','.js':'text/javascript','.mjs':'text/javascript','.wasm':'application/wasm','.css':'text/css','.json':'application/json','.ini':'text/plain','.png':'image/png'}
class H(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(self,*a): pass
    def do_POST(self):
        n=int(self.headers.get('Content-Length',0)); self.rfile.read(n); self.out(204,b'','text/plain')
    def out(self,code,b,t):
        self.send_response(code)
        for k,v in (('Content-Type',t),('Content-Length',str(len(b))),('Cache-Control','no-cache'),
            ('Cross-Origin-Opener-Policy','same-origin'),('Cross-Origin-Embedder-Policy','require-corp'),('Cross-Origin-Resource-Policy','same-origin')): self.send_header(k,v)
        self.end_headers()
        if self.command!='HEAD': self.wfile.write(b)
    def do_GET(self):
        p=urllib.parse.unquote(urllib.parse.urlsplit(self.path).path).strip('/').split('/')
        if '..' in p: return self.out(404,b'','text/plain')
        if p[0]=='rec': c=[os.path.join(REC,'idx'+p[1])]
        else: c=[os.path.join(R,'arms',*p),os.path.join(R,'common',*p[1:])]
        for f in c:
            if os.path.isfile(f):
                return self.out(200,open(f,'rb').read(),T.get(os.path.splitext(f)[1],'application/octet-stream'))
        self.out(404,b'','text/plain')
    do_HEAD=do_GET
http.server.ThreadingHTTPServer(('127.0.0.1',int(sys.argv[1])),H).serve_forever()
