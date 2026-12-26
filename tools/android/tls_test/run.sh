#!/bin/bash
# tls_test/run.sh [starts]: the Android build's curl and Mbed TLS (app/thirdparty) with several connections at once to
# a server of this machine, as the game makes them at every start. In Linux or WSL, about a minute. Three parts:
#   - that many starts (300) of a program that opens three connections at the same time
#   - 480 connections from 8 threads
#   - ThreadSanitizer over 24 connections from 4 threads
#
# mk9-lauta (2026-12-26): until 1.5.1-android.4 Mbed TLS was built without MBEDTLS_THREADING_C: every connection shared
# its keys and its random numbers with no lock. Of 300 starts, 191 ended in a crash and 28 more lost a connection.
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=${WORK:-$HOME/tls_test}
mkdir -p "$work"
cd "$work"
[ -f key.pem ] || openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 3650 -keyout key.pem \
    -out cert.pem -subj /CN=localhost -addext subjectAltName=DNS:localhost 2>/dev/null
for kind in plain tsan; do
    flags="-O1 -g"
    [ $kind = tsan ] && flags="$flags -fsanitize=thread"
    cmake -S "$here" -B $kind -G Ninja -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" > $kind.cmake.txt 2>&1
    cmake --build $kind -j 6 --target tls_test > $kind.build.txt 2>&1 || { tail -20 $kind.build.txt; exit 1; }
done
python3 - > server.txt 2>&1 <<'PY' &
import http.server, ssl
class Answer(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", "2000")
        self.end_headers()
        self.wfile.write(b"x" * 2000)
    def log_message(self, *a):
        pass
class Server(http.server.ThreadingHTTPServer):
    request_queue_size = 256
    def finish_request(self, request, address):  # the handshake in the connection's own thread
        self.RequestHandlerClass(context.wrap_socket(request, server_side=True), address, self)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain("cert.pem", "key.pem")
Server(("127.0.0.1", 8443), Answer).serve_forever()
PY
server=$!
trap 'kill $server 2>/dev/null' EXIT
sleep 1
status=0
url=https://localhost:8443/
starts=${1:-300}
failed=0
crashed=0
for ((i = 0; i < starts; ++i)); do
    code=0
    (plain/tls_test $url cert.pem 3 1 > start.txt 2>&1) 2> /dev/null || code=$?
    if [ $code = 1 ]; then failed=$((failed + 1)); elif [ $code != 0 ]; then crashed=$((crashed + 1)); fi
done
echo "== $starts starts with three connections at once: $crashed crashed, $failed lost a connection"
[ "$failed$crashed" = 00 ] || status=1
echo "== many connections"
plain/tls_test $url cert.pem 8 60 || status=1
echo "== ThreadSanitizer"
# setarch -R: it does not start with this kernel's address randomization
TSAN_OPTIONS="report_thread_leaks=0 exitcode=0" timeout 60 setarch "$(uname -m)" -R tsan/tls_test $url cert.pem 4 6 \
    > tsan.txt 2> races.txt || status=1
cat tsan.txt
races=$(grep -c "WARNING: ThreadSanitizer" races.txt || true)
echo "$races races"
grep -A4 "WARNING: ThreadSanitizer" races.txt | grep "#0" | sed 's/ *#0 //; s/ .*//' | sort | uniq -c | sort -rn | head -12
[ "$races" = 0 ] && grep -q " 0 failed" tsan.txt || status=1
exit $status
