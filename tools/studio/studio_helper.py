"""The host helper behind `purrstrap studio` (Studio/SPEC.md). It listens on this computer only, answers only the paired Studio device,
and does only what studio_actions.py lists. A passphrase that arrives goes to one signing program and is never printed or kept."""
import os
import socket
import sys
import threading
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "purrlink"))
import purrlink                                                                   # noqa: E402
import studio_protocol as proto                                                   # noqa: E402
from studio_actions import Refused                                                # noqa: E402

OPT_PAIR_WINDOW = purrlink.OPT_PAIR_WINDOW
IDLE_S = 90                     # a Studio that says nothing this long is gone (it pings every 20 s)


def default_state_dir():
    return os.path.join(os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config")), "purr-studio")


def computer_name():
    """This computer's name, short enough for the link's 16 characters with its suffix."""
    return (socket.gethostname().split(".")[0] or "PC")[:11]


class Helper:
    def __init__(self, studio, state_dir=None, port=proto.PORT, library=None, log=print):
        self.studio, self.port, self.log = studio, port, log
        self.lock = threading.Lock()
        self.session = self.link = None
        self.handshakes = threading.BoundedSemaphore(4)
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            self.listener.bind(("127.0.0.1", port))
            self.listener.listen(4)
        except OSError:
            self.listener.close()
            raise purrlink.Fail("port %d is taken (is another Studio helper running?)" % port) from None
        try:
            self.link = purrlink.Link(state_dir or default_state_dir(), port, (), library, name=computer_name(), broadcast=False, local_only=True)
            if not self.link.call("pxs_has_udp"):
                raise purrlink.Fail("UDP port %d is taken: the Studio could not pair" % port)
        except Exception:
            self.close()
            raise

    def close(self):
        with self.lock:
            session, self.session = self.session, None
        if session:
            session.close()
        try:
            self.listener.shutdown(socket.SHUT_RDWR)      # wakes serve()
        except OSError:
            pass
        self.listener.close()
        if self.link:
            self.link.close()

    def pair(self, seconds=120, yes=None):
        """Lets one device ask to pair and shows the six digits. True when paired."""
        self.link.call("pxs_option", OPT_PAIR_WINDOW, min(int(seconds), 300))
        try:
            return purrlink.answer_pairing(self.link, seconds, yes)
        finally:
            self.link.call("pxs_option", OPT_PAIR_WINDOW, 0)

    def pair_while(self, running, yes=None):
        """Lets one device ask to pair for as long as `running()` holds (the Studio machine's window). True when paired."""
        try:
            while running():
                self.link.call("pxs_option", OPT_PAIR_WINDOW, 300)        # the window closes by itself after 300 s: renewed
                if purrlink.answer_pairing(self.link, 2, yes):
                    return True
            return False
        finally:
            self.link.call("pxs_option", OPT_PAIR_WINDOW, 0)

    def serve(self):
        while True:
            try:
                conn, _ = self.listener.accept()
            except OSError:
                return
            if not self.handshakes.acquire(blocking=False):
                conn.close()
                continue
            threading.Thread(target=self._connection, args=(conn,), daemon=True).start()

    def _connection(self, conn):
        session = handle = None
        try:
            try:
                conn.settimeout(10)
                conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                if proto.recv_exact(conn, 4) != proto.MAGIC:
                    return
                accepted = self.link.accept(proto.recv_exact(conn, 152))
                if accepted is None:
                    self.log("studio: refused a device that is not paired")
                    return
                handle, reply, ident = accepted
                conn.sendall(reply)
                channel = proto.Channel(self.link, conn, handle, proto.MAX_FROM_STUDIO)
                typ, hello = channel.recv()
                if typ != proto.HELLO or hello.get("proto") != proto.VERSION:
                    self.log("studio: a Studio speaking another version")
                    return
                channel.send(proto.WELCOME, {"proto": proto.VERSION, "host": sys.platform, "name": computer_name()})
            finally:
                self.handshakes.release()
            session = Session(self, channel, conn)
            with self.lock:
                old, self.session = self.session, session       # one Studio at a time: the newest
            if old:
                old.close()
            self.log("studio: connected")
            conn.settimeout(IDLE_S)
            session.run()
        except (OSError, ConnectionError, proto.ProtocolError) as e:
            self.log("studio: connection closed (%s)" % e)
        finally:
            if session:
                session.close()
                if session.follower:                            # before its keys are freed: a late line must not be sealed with the next one's
                    session.follower.join(5)
            with self.lock:
                if self.session is session:
                    self.session = None
            if handle:
                self.link.call("pxs_stream_close", handle)
            conn.close()


class Session:
    def __init__(self, helper, channel, conn):
        self.helper, self.channel, self.conn = helper, channel, conn
        self.alive = True
        self.follower = None
        self.turn = threading.Lock()                        # a reply goes before the output of the job it started
        job = helper.studio.job
        self.older = helper.studio.jobs                     # jobs that began before this session: only what they say from now on
        self.job = job.id if job else 0
        self.next = job.count if job else 0
        self.told = job is None or job.finished.is_set()

    def close(self):
        self.alive = False
        try:
            self.conn.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def run(self):
        self.follower = threading.Thread(target=self._follow, daemon=True)
        self.follower.start()
        while self.alive:
            typ, obj = self.channel.recv()
            if typ == proto.PING:
                self.channel.send(proto.PONG)
            elif typ == proto.REQUEST:
                with self.turn:
                    self._request(obj)
            else:
                raise proto.ProtocolError("a message the helper does not take")

    def _request(self, obj):
        number, action, args = obj.get("id"), obj.get("action"), obj.get("args", {})
        if type(number) is not int:
            raise proto.ProtocolError("a request without a number")
        shown = {k: ("..." if k == "password" else v) for k, v in args.items()} if isinstance(args, dict) else "?"
        self.helper.log("studio: %.40s %.300s" % (action, shown))
        try:
            reply = {"id": number, "ok": True, "data": self.helper.studio.handle(action, args)}
        except Refused as e:
            reply = {"id": number, "ok": False, "error": str(e)}
        except Exception as e:                              # a fault in the helper is told, not fatal
            self.helper.log(traceback.format_exc())
            reply = {"id": number, "ok": False, "error": "the helper failed: %s" % type(e).__name__}
        self.channel.send(proto.REPLY, reply)

    def _follow(self):
        """Sends the running job's output as it comes, then that it finished."""
        try:
            while self.alive:
                with self.turn:
                    busy = self._tell()
                time.sleep(0.02 if busy else 0.1)
        except (OSError, ConnectionError, proto.ProtocolError):
            self.close()

    def _tell(self):
        job = self.helper.studio.job
        if job is None:
            return False
        if job.id != self.job:
            self.job, self.told = job.id, False
            self.next = 0 if job.id > self.older else job.count
        finished = job.finished.is_set()                    # before reading: nothing is added after it
        self.next, lost, lines = job.since(self.next)
        if lines or lost:
            self.channel.send(proto.OUTPUT, {"job": job.id, "lines": lines, "skipped": lost})
            return True
        if finished and not self.told:
            self.channel.send(proto.DONE, job.brief(tail=0))
            self.told = True
        return False
