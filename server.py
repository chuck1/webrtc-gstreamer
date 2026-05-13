
import argparse
import functools
from http.server import HTTPServer, BaseHTTPRequestHandler
from jinja2 import Environment, FileSystemLoader

class TemplateHandler(BaseHTTPRequestHandler):
    def __init__(self, *args):
        args = list(args)
        self.public_ip = args.pop(0)
        super().__init__(*args)

    def do_GET(self):
        print("GET")
        # Setup Jinja environment
        env = Environment(loader=FileSystemLoader('templates'))
        template = env.get_template('index.html')
       
        # Render and send response
        output = template.render(public_ip=self.public_ip)
        self.send_response(200)
        self.send_header("Content-type", "text/html")
        self.end_headers()
        self.wfile.write(output.encode('utf-8'))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("public_ip")
    args = parser.parse_args()

    server = HTTPServer(('0.0.0.0', 8001), functools.partial(TemplateHandler, args.public_ip))
    print("Server started")
    server.serve_forever()



main()

