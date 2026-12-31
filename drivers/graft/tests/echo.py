import socket,threading,http.server,functools
def h(c):
    try:
        while d:=c.recv(65536): c.sendall(d)
    except OSError as e: print(e,flush=True)
    c.close()
def echo():
    s=socket.create_server(('127.0.0.1',8097))
    while 1:
        c,a=s.accept(); print('conn',a,flush=True); threading.Thread(target=h,args=(c,),daemon=True).start()
threading.Thread(target=echo,daemon=True).start()
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        b=b"Hello from outside! This page reached PawOS through an unchanged Linux driver.\r\n"
        self.send_response(200); self.send_header('Content-Length',str(len(b))); self.send_header('Content-Type','text/plain'); self.end_headers(); self.wfile.write(b)
http.server.ThreadingHTTPServer(('127.0.0.1',8098),H).serve_forever()
