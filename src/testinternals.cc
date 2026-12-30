/*
 Copyright (C) 2018-2026 Fredrik Öhrström (gpl-3.0-or-later)

 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include"address.h"
#include"cmdline.h"
#include"config.h"
#include"drivers.h"
#include"formula_implementation.h"
#include"manufacturers.h"
#include"meters.h"
#include"printer.h"
#include"serial.h"
#include"shell.h"
#include"threads.h"
#include"translatebits.h"
#include"util.h"
#include"wmbus.h"
#include"wmbus_utils.h"
#include"wmbus_iu891a.h"
#include"wmbus_metise.h"
#include"dvparser.h"
#include"xmq.h"
#include <poll.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <fstream>
#include <fcntl.h>

#include"crypto/aes.h"
#include"crypto/aescmac.h"
#include"crypto/crc16.h"

#include"utils/signal_handling.h"

#include<assert.h>
#include<cmath>
#include<string.h>
#include<set>

using namespace std;

// This is test specific verbose.
bool verbose_ = false;

#define LIST_OF_TESTS \
    X(serial_command) \
    X(serial_settings_restart) \
    X(efr32_detect) \
    X(addresses) \
    X(dynamic_loading)                        \
    X(crc)            \
    X(compact_crc)    \
    X(dvparser)       \
    X(bcd_measurements) \
    X(lvar)           \
    X(type_m)         \
    X(combinable_scale) \
    X(value_to_string) \
    X(ixmlparser)      \
    X(devices)        \
    X(linkmodes)      \
    X(ids)            \
    X(kdf)            \
    X(periods)        \
    X(device_parsing) \
    X(meters)         \
    X(months)         \
    X(years)          \
    X(aes)            \
    X(aes_ccm_tag)    \
    X(sbc)            \
    X(hex)            \
    X(translate)                                \
    X(translate_unknown_bits)                   \
    X(translate_pre_shift_right)                \
    X(slip)                                     \
    X(iu891a_slip)                              \
    X(metise)                                   \
    X(dvs)                                      \
    X(ascii_detection)                          \
    X(status_join)                              \
    X(status_sort)                              \
    X(field_matcher)                            \
    X(units_extraction)                         \
    X(si_units_siexp)                           \
    X(si_units_basic)                           \
    X(si_units_conversion)                      \
    X(formulas_building_consts)                 \
    X(formulas_building_meters)                 \
    X(formulas_datetimes)                       \
    X(formulas_parsing_1)                       \
    X(formulas_parsing_2)                       \
    X(formulas_multiply_constants)              \
    X(formulas_divide_constants)                \
    X(formulas_sqrt_constants)                  \
    X(formulas_errors)                          \
    X(formulas_dventries)                       \
    X(formulas_stringinterpolation)             \
    X(formulas_rounding)                        \
    X(formulas_extended_ops)                    \
    X(response_waiter)                          \
    X(ignore_duplicates)                        \

#define X(t) void test_##t();
LIST_OF_TESTS
#undef X

// Test if we should run this test based on the command line pattern.
bool test(const char *test_name, const char *pattern)
{
    if (pattern == NULL)
    {
        if (verbose_) printf("Test %s\n", test_name);
        return true;
    }
    bool ok = strstr(test_name, pattern) != NULL;
    if (ok) info("Test %s\n", test_name);
    return ok;
}

int main(int argc, char **argv)
{
    prepareBuiltinDrivers();

    const char *pattern = NULL;

    int i = 1;
    while (i < argc)
    {
        if (!strcmp(argv[i], "--verbose"))
        {
            verbose_ = true;
        }
        else
        if (!strcmp(argv[i], "--debug"))
        {
            verbose_ = true;
            debugEnabled(true);
        }
        else
        if (!strcmp(argv[i], "--trace"))
        {
            verbose_ = true;
            debugEnabled(true);
            traceEnabled(true);
        }
        else
        {
            pattern = argv[i];
        }
        i++;
    }
    onExit([](){});

#define X(x) if (test(#x, pattern)) test_##x();
LIST_OF_TESTS
#undef X

    return 0;
}

void test_compact_crc()
{
    // The format of a kamwater compact frame.
    vector<uchar> format;
    hex2bin("04FF2304134413426C023B92013BA2013B06FF1BA1015B91015BA10167", &format);
    uint16_t sig = crc16_EN13757(&format[0], format.size());
    assert(sig == 0xA9F3);
    registerCompactFormatForMVT({ 0x2c37, 0x3c, 0x06 }, sig, format);

    // Frame type B, DLL CRC 0xbf70 last. ELL without encryption, ELL payload CRC 0x8009.
    vector<uchar> good;
    hex2bin("3644372c235708273c068d20af00000000098079f3a9a73b"
            "000000000709000018080000413b00002e000000ffffffffffff1f2616" "bf70", &good);

    // Same telegram, but two bits were flipped on the air after the sender added all CRCs:
    //   total byte (0x07 -> 0x06, 0.001 m3 less) and acoustic noise byte (0xff -> 0xfd),
    //   bit 231 and bit 382 counted from the start of the frame, 151 bits apart.
    // The DLL CRC 0xbf70 and the ELL payload CRC 0x8009 are still the same, and still valid.
    vector<uchar> bad;
    hex2bin("3644372c235708273c068d20af00000000098079f3a9a73b"
            "000000000609000018080000413b00002e000000fffffffdffff1f2616" "bf70", &bad);

    {
        vector<uchar> frame = good;
        bool ok = trimCRCsFrameFormatB(frame);
        assert(ok);
        Telegram t;
        MeterKeys mk;
        ok = t.parse(frame, &mk, false);
        if (!ok || t.dv_entries.size() == 0)
        {
            printf("ERROR! the compact frame with a correct CRC must parse.\n");
            assert(ok);
        }
    }

    {
        vector<uchar> frame = bad;
        bool ok = trimCRCsFrameFormatB(frame);
        if (!ok)
        {
            printf("ERROR! the format B DLL CRC should not see the two flipped bits.\n");
            assert(ok);
        }
        // The ELL payload CRC is also valid for the corrupted payload (bytes 19 and onwards).
        uint16_t ell_crc = crc16_EN13757(&frame[19], frame.size()-19);
        assert(ell_crc == 0x8009 && frame[17] == 0x09 && frame[18] == 0x80);

        Telegram t;
        MeterKeys mk;
        ok = t.parse(frame, &mk, false);
        if (ok)
        {
            printf("ERROR! the compact frame CRC must reject the two flipped bits.\n");
            assert(!ok);
        }
    }
}

void test_crc()
{
    unsigned char data[4];
    data[0] = 0x01;
    data[1] = 0xfd;
    data[2] = 0x1f;
    data[3] = 0x01;

    uint16_t crc = crc16_EN13757(data, 4);
    if (crc != 0xcc22) {
        printf("ERROR! %4x should be cc22\n", crc);
    }
    data[3] = 0x00;

    crc = crc16_EN13757(data, 4);
    if (crc != 0xf147) {
        printf("ERROR! %4x should be f147\n", crc);
    }

    uchar block[10];
    block[0]=0xEE;
    block[1]=0x44;
    block[2]=0x9A;
    block[3]=0xCE;
    block[4]=0x01;
    block[5]=0x00;
    block[6]=0x00;
    block[7]=0x80;
    block[8]=0x23;
    block[9]=0x07;

    crc = crc16_EN13757(block, 10);

    if (crc != 0xaabc) {
        printf("ERROR! %4x should be aabc\n", crc);
    }

    block[0]='1';
    block[1]='2';
    block[2]='3';
    block[3]='4';
    block[4]='5';
    block[5]='6';
    block[6]='7';
    block[7]='8';
    block[8]='9';

    crc = crc16_EN13757(block, 9);

    if (crc != 0xc2b7) {
        printf("ERROR! %4x should be c2b7\n", crc);
    }
}

void test_serial_command()
{
    fprintf(stderr, "Testing complicated spawning of sub shells...\n");

    // Closed standard descriptors must not alias the socketpair endpoints.
    pid_t probe = fork();
    assert(probe >= 0);

    if (probe == 0)
    {
        // Close stdin, stdout and stderr.
        close(0); close(1); close(2);
        int fd, pid;
        if (!invokeBidirBackgroundShell("/bin/sh", {"-c", "exec cat"}, {}, &fd, &pid))
        {
            // Failed to start cat to redirect input to output.
            _exit(1);
        }
        uchar sent[] = {0, 255, 128, 10};
        if (::send(fd, sent, sizeof(sent), 0) != sizeof(sent))
        {
            // Failed to send data.
            _exit(2);
        }
        struct pollfd pfd = { fd, POLLIN, 0 };
        if (poll(&pfd, 1, 2000) != 1)
        {
            // Failed to poll.
            _exit(3);
        }
        uchar got[sizeof(sent)];
        size_t count = 0;
        while (count < sizeof(got))
        {
            int n = read(fd, got+count, sizeof(got)-count);
            if (n <= 0) _exit(4);
            count += n;
        }
        stopBackgroundShell(pid);
        close(fd);
        _exit(memcmp(sent, got, sizeof(sent)) == 0 ? 0 : 5);
    }

    int status;
    // waitpid can be interrupted by the SIGCHLD handler we installed in
    // main() (via onExit()), in which case it returns -1/EINTR without
    // reaping the child. Retry until it is reaped (portable pattern).
    int rpid;
    do { rpid = waitpid(probe, &status, 0); } while (rpid < 0 && errno == EINTR);

    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    fprintf(stderr, "OK: simple subshell with cat\n");

    auto manager = createSerialCommunicationManager(0, false);

    // Prep some pseudo-random bytes.
    vector<uchar> bytes;
    for (int i = 0; i < 4096; i++) bytes.push_back(i & 255);

    // Define a local function to receive data.
    auto receive = [](shared_ptr<SerialDevice> sd, size_t size) {
        vector<uchar> result;
        for (int tries = 0; result.size() < size && tries < 50; tries++)
        {
            struct pollfd pfd = { sd->fd(), POLLIN, 0 };
            if (poll(&pfd, 1, 100) <= 0) continue;
            vector<uchar> part;
            sd->receive(&part);
            result.insert(result.end(), part.begin(), part.end());
        }
        return result;
    };

    // Use stdbuf to ensure unbuffered I/O with cat
    auto reply = manager->createSerialDeviceCommand("test_cmd", "/bin/sh",
              {"-c", "printf 'r2' >&2 ; exec cat"}, {}, "test", true);
    assert(!reply->readonly());

    for (int session = 1; session <= 4; session++)
    {
        assert(reply->open(false));
        for (int i = 0; i < 8; i++)
        {
            assert(reply->sendAndCloseAfter(bytes));
            // Receive the full 4096 bytes back and verify equality
            assert(receive(reply, bytes.size()) == bytes);
        }
        reply->close();
        assert(reply->isClosed());
        assert(!reply->send(bytes));
    }

    assert(reply->isClosed());
    fprintf(stderr, "\nOK: repeated open,send,receive,close works\n");

    auto echo = manager->createSerialDeviceCommand("test_echo", "/bin/sh",
              {"-c", "printf 'r3' >&2; exec cat"}, {}, "test", true);
    assert(!echo->readonly());

    // Close callbacks must run without the serial write lock. Otherwise
    // they can deadlock with manager shutdown or a sender on another thread.
    probe = fork();
    assert(probe >= 0);
    if (probe == 0)
    {
        assert(echo->open(false));
        manager->onDisappear(echo.get(), [&]() {
            thread sender([&]() { assert(!echo->send(bytes)); });
            sender.join();
        });
        // Wait a bit before closing, so that the waitpid below gets up and running.
        usleep(100000);
        echo->close();
        _exit(0);
    }

    int callback_status = 0;
    pid_t finished = 0;
    for (int tries = 0; !finished && tries < 100; tries++)
    {
        fprintf(stderr, "!");
        finished = waitpid(probe, &callback_status, WNOHANG);
        if (finished < 0 && errno == EINTR) continue;
        if (!finished) sleep(1);
    }
    if (!finished)
    {
        fprintf(stderr, "KILL ");
        kill(probe, SIGKILL);
        do { finished = waitpid(probe, &callback_status, 0); } while (finished < 0 && errno == EINTR);
    }
    assert(finished == probe && WIFEXITED(callback_status) && WEXITSTATUS(callback_status) == 0);
    fprintf(stderr, "\nOK: on disappear callback works\n");

    // A dead peer must return a send error, not terminate us with SIGPIPE.
    // sending x to stdout.
    auto dead = manager->createSerialDeviceCommand("test_dead", "/bin/sh",
                 {"-c", "printf x"}, {}, "test", true);
    assert(dead->open(false));
    // Let the child exit without consuming stdout, then test the send path.
    // Wait until the peer has hung up, a fixed sleep is cut short by any SIGCHLD.
    // No events are requested, since the unread x would make POLLIN return at once,
    // POLLHUP is always reported. Retry when a signal interrupts the poll.
    for (int tries = 0; tries < 50; tries++)
    {
        struct pollfd pfd = { dead->fd(), 0, 0 };
        int ready = poll(&pfd, 1, 100);
        if (ready > 0 && (pfd.revents & (POLLHUP | POLLERR))) break;
    }
    bool send_ok = dead->send(bytes);
    if (send_ok) fprintf(stderr, "should send fail?\n");
    assert(!send_ok);
    // Read x from stdout.
    assert(receive(dead, 1) == vector<uchar>({'x'}));
    //assert(dead->isClosed());
    dead->close();

    fprintf(stderr, "OK: a dead subshell returns send error, not SIGPIPE\n");

    // Producer commands final arg false, still have the existing read-only contract.
    auto producer = manager->createSerialDeviceCommand("test_producer", "/bin/sh",
                                                       {"-c", "printf y"}, {}, "test", false);
    assert(producer->readonly());
    assert(producer->open(false));
    assert(!producer->send(bytes));
    assert(receive(producer, 1) == vector<uchar>({'y'}));
    producer->close();

    fprintf(stderr, "OK: read-only works\n");
}

void test_serial_settings_restart()
{
    fprintf(stderr, "Testing complicated restarting sub shell when serial bps/parity changes.\n");
    {
        auto validation_manager = createSerialCommunicationManager(0, false);
        int master = posix_openpt(O_RDWR | O_NOCTTY);
        assert(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
        Detected tty_detected;
        tty_detected.setAsFound("", DEVICE_RAWTTY, 2400, false, {});
        tty_detected.found_file = ptsname(master);
        auto tty_bus = openRawTTY(tty_detected, validation_manager, nullptr);
        assert(tty_bus->serial()->working());
        int fd = tty_bus->serial()->fd();
        assert(!tty_bus->serial()->setSerialSettings(14400, PARITY::EVEN));
        assert(tty_bus->serial()->fd() == fd && tty_bus->isWorking());
        assert(!tty_bus->serial()->serialSettingsChanged());
        close(master); // Simulate the TTY disappearing before a reopen.
        assert(!tty_bus->serial()->setSerialSettings(9600, PARITY::EVEN));
        assert(!tty_bus->isWorking() && tty_bus->serial()->isClosed());
        assert(!tty_bus->serial()->resetting());
    }
    char logfile[] = "/tmp/wmbusmeters-cmd-XXXXXX";
    int logfd = mkstemp(logfile);
    assert(logfd >= 0);
    close(logfd);
    string completefile = string(logfile) + ".complete";
    auto manager = createSerialCommunicationManager(0, true);
    auto serial = manager->createSerialDeviceCommand("test_restart", "/bin/sh",
                 {"-c", "exec sh tests/cmd_cul.sh"}, {string("CMD_TEST_LOG=") + logfile}, "test", true);
    Detected detected;
    LinkModeSet lms;
    lms.addLinkMode(LinkMode::T1);
    detected.setAsFound("", DEVICE_CUL, 38400, false, lms);
    auto bus = openCUL(detected, manager, serial);
    // The command is a script, there is no dongle that needs time to shut down.
    bus->setResetShutdownDelay(0);
    manager->startEventLoop();
    bus->setLinkModes(lms);
    // Each command invocation logs its serial settings as the very first
    // thing it does. The parent cannot know exactly when the newly spawned
    // command has started executing, so give observations a bounded grace
    // period instead of reading once and risking a race.
    auto loglines = [&]() {
        ifstream input(logfile);
        vector<string> result;
        string line;
        while (getline(input, line)) result.push_back(line);
        return result;
    };
    auto wait_for_lines = [&](size_t expected) {
        time_t deadline = time(NULL) + 5;
        for (;;)
        {
            vector<string> lines = loglines();
            if (lines.size() == expected) return lines;
            if (time(NULL) >= deadline) return lines;
            usleep(50 * 1000);
        }
    };
    // A session that received the expected CUL commands (brt and X21) logs its pid
    // to the complete file, this verifies the CUL command exchange.
    auto session_pid = [](const string &line) { return line.substr(line.rfind('/')+1); };
    auto wait_for_complete = [&](const string &pid) {
        time_t deadline = time(NULL) + 5;
        for (;;)
        {
            ifstream input(completefile);
            string line;
            while (getline(input, line)) if (line == pid) return true;
            if (time(NULL) >= deadline) return false;
            usleep(50 * 1000);
        }
    };
    auto initial = wait_for_lines(1);
    assert(initial.size() == 1 && initial[0].find("38400/n/") == 0);
    assert(wait_for_complete(session_pid(initial[0])));
    assert(bus->serial()->setSerialSettings(38400, PARITY::NONE));
    assert(wait_for_lines(1).size() == 1); // Same settings must not restart.
    assert(bus->serial()->setSerialSettings(9600, PARITY::EVEN));
    assert(!serial->serialSettingsChanged() && bus->isWorking());
    assert(bus->serial()->setSerialSettings(9600, PARITY::EVEN)); // Same settings must not restart.
    assert(bus->reset()); // Normal resets retain the latest settings.
    // reset() re-establishes the link modes, which requires the restarted
    // command to be up, so waiting a bounded amount of time for the log
    // lines gives a deterministic view of every session that happened.
    auto sessions = wait_for_lines(3);
    assert(sessions.size() == 3);
    assert(sessions[0].find("38400/n/") == 0);
    assert(sessions[1].find("9600/e/") == 0);
    assert(sessions[2].find("9600/e/") == 0);
    assert(sessions[0].substr(sessions[0].rfind('/')) != sessions[1].substr(sessions[1].rfind('/')));
    assert(sessions[1].substr(sessions[1].rfind('/')) != sessions[2].substr(sessions[2].rfind('/')));
    // The link modes are set again after the reset.
    assert(wait_for_complete(session_pid(sessions[2])));
    bus->close();
    manager->stop();
    manager->waitForStop();
    unlink(logfile);
    unlink(completefile.c_str());
}

// Pretend to be a wmbus-efr32 dongle on a pty: answer ID? (after an RX line,
// as a busy dongle would) if answer is true, otherwise stay silent.
static AccessCheck efr32_detect_on_pty(bool answer, Detected *detected)
{
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    assert(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    detected->found_file = ptsname(master);
    bool stop = false;
    std::thread dongle([&]() {
        string received;
        while (!stop)
        {
            struct pollfd pfd = { master, POLLIN, 0 };
            if (poll(&pfd, 1, 50) <= 0) continue;
            char buf[64];
            ssize_t n = read(master, buf, sizeof(buf));
            if (n <= 0) continue;
            received.append(buf, n);
            if (answer && received.find("ID?\n") != string::npos)
            {
                const char *reply =
                    "RX:1:-80:C:A:0947372C8049715442161E96\r\n"
                    "ID:wmbus-efr32:2:v1.0:cube2v0:zgm130s:0011223344556677\r\n";
                assert(write(master, reply, strlen(reply)) == (ssize_t)strlen(reply));
                received.clear();
            }
        }
    });
    auto manager = createSerialCommunicationManager(0, false);
    AccessCheck ac = detectEFR32(detected, manager);
    stop = true;
    dongle.join();
    close(master);
    return ac;
}

void test_efr32_detect()
{
    Detected detected;
    assert(efr32_detect_on_pty(true, &detected) == AccessCheck::AccessOK);
    assert(detected.found_type == DEVICE_EFR32);
    assert(detected.found_bps == 115200);
    assert(detected.found_device_id == "0011223344556677");

    Detected silent;
    assert(efr32_detect_on_pty(false, &silent) == AccessCheck::NoProperResponse);
}

bool tst_parse(const char *data, std::unordered_map<std::string,std::pair<int,DVEntry>> *dv_entries, int testnr)
{
    debug("\n\nTest nr %d......\n\n", testnr);
    bool b;
    Telegram t;
    vector<uchar> databytes;
    hex2bin(data, &databytes);
    vector<uchar>::iterator i = databytes.begin();

    b = parseDV(&t, databytes, i, databytes.size(), dv_entries);

    return b;
}

bool tst_ixmlparse(const char *hex, const char *grammar, std::unordered_map<std::string,std::pair<int,DVEntry>> *dv_entries, int testnr)
{
    debug("\n\nTest ixml parse nr %d......\n\n", testnr);
    bool b;
    XMQDoc *ixml = NULL;
    XMQStatus rc = xmqNewDoc(&ixml);
    assert(rc == XMQ_OK);
    b = xmqParseBufferWithType(ixml, grammar, NULL, NULL, XMQ_CONTENT_IXML, 0) == XMQ_OK;
    if (!b) {
        fprintf(stderr, "Failed to parse IXML grammar: %s\n", grammar);
        return false;
    }

    string data(hex);
    Telegram t;
    b = parseWithIXML(&t, 0, data, ixml, dv_entries);
    if (!b) {
        fprintf(stderr, "Failed to parse %s using IXML grammar: %s\n", hex, grammar);
        return false;
    }
    xmqFreeDoc(ixml);

    return b;
}

void tst_double(unordered_map<string,pair<int,DVEntry>> &values, const char *key, double v, int testnr)
{
    int offset;
    double value;
    bool b =  extractDVdouble(&values,
                              key,
                              &offset,
                              &value);

    if (!b || value != v) {
        fprintf(stderr, "Error in dvparser testnr %d: got %lf but expected value %lf for key %s\n", testnr, value, v, key);
    }
}

void tst_string(unordered_map<string,pair<int,DVEntry>> &values, const char *key, const char *v, int testnr)
{
    int offset;
    string value;
    bool b = extractDVHexString(&values,
                                key,
                                &offset,
                                &value);
    if (!b || value != v) {
        fprintf(stderr, "Error in dvparser testnr %d: got \"%s\" but expected value \"%s\" for key %s\n", testnr, value.c_str(), v, key);
    }
}

void tst_date(unordered_map<string,pair<int,DVEntry>> &values, const char *key, string date_expected, int testnr)
{
    int offset;
    struct tm value;
    bool b = extractDVdate(&values,
                           key,
                           &offset,
                           &value);

    char buf[256];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &value);
    string date_got = buf;
    if (!b || date_got != date_expected) {
        fprintf(stderr, "Error in dvparser testnr %d:\ngot >%s< but expected >%s< for key %s\n\n", testnr, date_got.c_str(), date_expected.c_str(), key);
    }
}

void tst_no_key(unordered_map<string,pair<int,DVEntry>> &values, const char *key, int testnr)
{
    if (hasKey(&values, key))
    {
        fprintf(stderr, "Error in dvparser testnr %d: key %s should not exist\n", testnr, key);
    }
}

void tst_subunit(unordered_map<string,pair<int,DVEntry>> &values, const char *key, int expected_subunit, int testnr)
{
    if (!hasKey(&values, key))
    {
        fprintf(stderr, "Error in dvparser testnr %d: key %s does not exist\n", testnr, key);
        return;
    }

    int got = values[key].second.subunit_nr.intValue();
    if (got != expected_subunit)
    {
        fprintf(stderr, "Error in dvparser testnr %d: key %s subunit %d but expected %d\n",
                testnr, key, got, expected_subunit);
    }
}

void tst_combinable(unordered_map<string,pair<int,DVEntry>> &values, const char *key, VIFCombinable vc, bool expected, int testnr)
{
    if (!hasKey(&values, key))
    {
        fprintf(stderr, "Error in dvparser testnr %d: key %s does not exist\n", testnr, key);
        return;
    }

    bool got = values[key].second.combinable_vifs.count(vc) > 0;
    if (got != expected)
    {
        fprintf(stderr, "Error in dvparser testnr %d: key %s %s combinable %s\n",
                testnr, key, got ? "has unexpected" : "is missing", toString(vc));
    }
}

void test_bcd_measurements()
{
    const char *keys[] = {"0913", "0A13", "0B13", "0C13", "0E13"};
    const int sizes[] = {1, 2, 3, 4, 6};
    int testnr = 1;
    for (int i = 0; i < 5; ++i)
    {
        const string key = keys[i];
        const size_t digits = sizes[i] * 2;
        vector<string> invalid = {string(digits, 'A'), string(digits, 'F')};
        for (size_t pos = 0; pos < digits; ++pos)
        {
            string value(digits, '0');
            value[pos] = 'A';
            invalid.push_back(value);
        }
        for (const string &value : invalid)
        {
            unordered_map<string,pair<int,DVEntry>> entries;
            tst_parse((key + value).c_str(), &entries, testnr++);
            double decoded = 0;
            bool ok = entries.at(key).second.extractDouble(&decoded, false, false);
            assert(ok == (value != string(digits, 'F')));
            assert(std::isnan(decoded));
        }
        for (const bool negative : {false, true})
        {
            string value(digits, '0');
            value[1] = '5';
            if (negative) value[digits - 2] = 'F';
            unordered_map<string,pair<int,DVEntry>> entries;
            tst_parse((key + value).c_str(), &entries, testnr++);
            double decoded = 0;
            assert(entries.at(key).second.extractDouble(&decoded, false, false));
            assert(decoded == (negative ? -5 : 5));
        }
    }
}

void test_dvparser()
{
    unordered_map<string,pair<int,DVEntry>> dv_entries;

    int testnr = 1;
    tst_parse("2F 2F 0B 13 56 34 12 8B 82 00 93 3E 67 45 23 0D FD 10 0A 30 31 32 33 34 35 36 37 38 39 0F 88 2F", &dv_entries, testnr);
    tst_double(dv_entries, "0B13", 123.456, testnr);
    tst_double(dv_entries, "8B8200933E", 234.567, testnr);
    tst_string(dv_entries, "0DFD10", "30313233343536373839", testnr);

    testnr++;
    dv_entries.clear();
    tst_parse("82046C 5f1C", &dv_entries, testnr);
    tst_date(dv_entries, "82046C", "2010-12-31 00:00:00", testnr); // 2010-dec-31

    testnr++;
    dv_entries.clear();
    tst_parse("0C1348550000426CE1F14C130000000082046C21298C0413330000008D04931E3A3CFE3300000033000000330000003300000033000000330000003300000033000000330000003300000033000000330000004300000034180000046D0D0B5C2B03FD6C5E150082206C5C290BFD0F0200018C4079678885238310FD3100000082106C01018110FD610002FD66020002FD170000", &dv_entries, testnr);
    tst_double(dv_entries, "0C13", 5.548, testnr);
    tst_date(dv_entries, "426C", "2127-01-01 00:00:00", testnr); // 2127-jan-1

    tst_date(dv_entries, "82106C", "2000-01-01 00:00:00", testnr); // 2000-jan-1

    testnr++;
    dv_entries.clear();
    tst_parse("426C FE04", &dv_entries, testnr);
    tst_date(dv_entries, "426C", "2007-04-30 00:00:00", testnr);

    testnr++;
    dv_entries.clear();
    tst_parse("446C 0C0DD62C", &dv_entries, testnr);
    tst_date(dv_entries, "446C", "2022-12-22 13:12:00", testnr);

    testnr++;
    dv_entries.clear();
    tst_parse("466C 2D0C0DD62C33", &dv_entries, testnr);
    tst_date(dv_entries, "466C", "2022-12-22 13:12:45", testnr);

    testnr++;
    dv_entries.clear();
    // Base value + inverse compact profile, increment mode "increments" (01b), 1 month spacing.
    // spacing control 0x72: mode=01b, spacing unit=11b (days/month), element size=dif low nibble 0x2.
    // spacing value 0xFE: one month.
    // base=1.000, deltas=0.005 and 0.007 => older values 0.995 and 0.988.
    tst_parse("0213E803 0D9313 06 72FE05000700", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.995, testnr);
    tst_double(dv_entries, "8201137F77", 0.988, testnr);

    testnr++;
    dv_entries.clear();
    // Base value + inverse compact profile, increment mode "decrements" (10b), 1 month spacing.
    // base=1.000, deltas=0.005 and 0.007 => older values 1.005 and 1.012.
    tst_parse("0213E803 0D9313 06 B2FE05000700", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 1.005, testnr);
    tst_double(dv_entries, "8201137F77", 1.012, testnr);

    testnr++;
    dv_entries.clear();
    // Base value + inverse compact profile, increment mode "signed difference" (11b), 1 month spacing.
    // difference = younger - older. base=1.000, diff=-0.005 then +0.007 => older values 1.005 and 0.998.
    tst_parse("0213E803 0D9313 06 F2FEFBFF0700", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 1.005, testnr);
    tst_double(dv_entries, "8201137F77", 0.998, testnr);

    testnr++;
    dv_entries.clear();
    // spacing value 0xFD with spacing unit 11b means half-month spacing (Annex F.8).
    tst_parse("0213E803 0D9313 04 72FD0500", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.995, testnr);

    testnr++;
    dv_entries.clear();
    // spacing value 0 means values are an array (not spaced in time); parser should still decode values.
    tst_parse("0213E803 0D9313 04 72000500", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.995, testnr);

    testnr++;
    dv_entries.clear();
    // spacing value 251 is reserved and compact profile shall be rejected.
    tst_parse("0213E803 0D9313 04 72FB0500", &dv_entries, testnr);
    tst_no_key(dv_entries, "42137F77", testnr);

    testnr++;
    dv_entries.clear();
    // spacing value 253 is reserved for spacing units 00b..10b (half-month only valid with 11b).
    // compact profile shall be rejected for this invalid combination.
    tst_parse("0213E803 0D9313 04 52FD0500", &dv_entries, testnr);
    tst_no_key(dv_entries, "42137F77", testnr);

    testnr++;
    dv_entries.clear();
    // Absolute mode (00b) with binary signed values: no delta reconstruction is performed.
    // Value 0xFFFB should decode as -5 (with energy scaling => -0.005 kWh).
    tst_parse("0213E803 0D9313 04 32FEFBFF", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", -0.005, testnr);

    testnr++;
    dv_entries.clear();
    // Increments mode: first delta valid, second delta is invalid (all-FF for unsigned),
    // so processing shall stop and later slots shall be ignored.
    tst_parse("0213E803 0D9313 08 72FE0500FFFF0700", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.995, testnr);
    tst_no_key(dv_entries, "8201137F77", testnr);

    testnr++;
    dv_entries.clear();
    // Signed-difference mode: first difference valid, second is illegal signed minimum
    // (0x8000), so processing shall stop from that slot onward.
    tst_parse("0213E803 0D9313 08 F2FE010000800700", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.999, testnr);
    tst_no_key(dv_entries, "8201137F77", testnr);

    testnr++;
    dv_entries.clear();
    // Inverse compact profile with spacing value 2 and spacing unit days.
    // Base date 2024-01-10 => generated history dates 2024-01-08 and 2024-01-06.
    tst_parse("820413E803 82046C0A31 8D04931306720205000300", &dv_entries, testnr);
    tst_double(dv_entries, "C204137F77", 0.995, testnr);
    tst_double(dv_entries, "8205137F77", 0.992, testnr);
    tst_date(dv_entries, "C2046C7F77", "2024-01-08 00:00:00", testnr);
    tst_date(dv_entries, "82056C7F77", "2024-01-06 00:00:00", testnr);

    testnr++;
    dv_entries.clear();
    // Inverse compact profile with half-month spacing (253 + days/month unit).
    // Base date 2024-01-16 => generated history dates 2024-01-01 and 2023-12-16.
    tst_parse("0213E803 026C1031 0D9313 06 72FD05000300", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.995, testnr);
    tst_double(dv_entries, "8201137F77", 0.992, testnr);
    tst_date(dv_entries, "426C7F77", "2024-01-01 00:00:00", testnr);
    tst_date(dv_entries, "82016C7F77", "2023-12-16 00:00:00", testnr);

    testnr++;
    dv_entries.clear();
    // Compact profile with register numbers (VIFE 1Eh): first profile value belongs to next register.
    // Base storage/register #8 with base date 2024-01-16 and base value 1000.
    // Profile values 1001 and 1002 shall map to storage/register #9 and #10 in forward order.
    tst_parse("820413E803 82046C1031 8D04931E0632FEE903EA03", &dv_entries, testnr);
    tst_double(dv_entries, "C204137F77", 1.001, testnr);
    tst_double(dv_entries, "8205137F77", 1.002, testnr);
    tst_date(dv_entries, "C2046C7F77", "2024-02-16 00:00:00", testnr);
    tst_date(dv_entries, "82056C7F77", "2024-03-16 00:00:00", testnr);

    testnr++;
    dv_entries.clear();
    // spacing value 0 means array mode; spacing unit addresses column number.
    // Here spacing unit 01b => column 2, which maps to subunit offset +1.
    tst_parse("0213E803 0D9313 04 12000500", &dv_entries, testnr);
    tst_double(dv_entries, "42137F77", 0.005, testnr);
    tst_subunit(dv_entries, "42137F77", 1, testnr);

    testnr++;
    dv_entries.clear();
    // OMS Spec Vol.2 (Issue 5.0.1) Annex G, Table G.6: inverse compact profile of a water meter.
    // Base value 1013 l and base time 2008-05-31 on storage 8, spacing control 7Ah (increments,
    // full month, 4 digit BCD), spacing value FEh (one month), elements 258, 332, 214, 144.
    // Note that the base value is coded as 8 digit BCD while the increments are 4 digit BCD.
    // Table G.7 prints the expected single data points: storage 9..12 carry 755, 423, 209 and
    // 65 litres at 2008-04-30, 2008-03-31, 2008-02-29 and 2008-01-31. The keys below are the
    // data information blocks from that table, CC 04 13 and so on.
    tst_parse("8C041313100000 82046C1F15 8D0493130A7AFE58023203140244 01", &dv_entries, testnr);
    tst_double(dv_entries, "CC04137F77", 0.755, testnr);
    tst_double(dv_entries, "8C05137F77", 0.423, testnr);
    tst_double(dv_entries, "CC05137F77", 0.209, testnr);
    tst_double(dv_entries, "8C06137F77", 0.065, testnr);
    tst_date(dv_entries, "C2046C7F77", "2008-04-30 00:00:00", testnr);
    tst_date(dv_entries, "82056C7F77", "2008-03-31 00:00:00", testnr);
    tst_date(dv_entries, "C2056C7F77", "2008-02-29 00:00:00", testnr);
    tst_date(dv_entries, "82066C7F77", "2008-01-31 00:00:00", testnr);

    testnr++;
    dv_entries.clear();
    // Application layer of an EMH electricity meter (EMH 00/02) sending TAF7 data as described
    // by OMS Spec Vol.2 Annex R. Two inverse compact profiles on storage 3, spacing control 41h
    // (increments, 1 byte) and spacing value 08h (8 seconds), 34 elements each.
    // The import base value is a 64 bit binary 95772 Wh, so the readings derived from the 1 byte
    // increments are stored as 64 bit binary as well. Increments are 0 Wh and 1 Wh here, which
    // matches the 90 W reported as current power in the same telegram.
    tst_parse("2F2F 0700285EB50500000000 07803C3408000000000000 0728905F010000000000 04208F841601"
              "01FD971D00 C1017402 C401208D841601 C701031C76010000000000"
              "CD01831324410800010000000001000000000100000001000000000100000000010000000001000000"
              "C701833C0200000000000000"
              "CD0183933C244108000000000000000000000000000000000000000000000000000000000000000000",
              &dv_entries, testnr);
    tst_double(dv_entries, "C70103", 95.772, testnr);
    tst_double(dv_entries, "8702037F77", 95.772, testnr);
    tst_double(dv_entries, "C702037F77", 95.771, testnr);
    tst_double(dv_entries, "8703037F77", 95.771, testnr);
    // The backward flow profile keeps its own base value of 2 Wh, it must not pick up the import one.
    tst_double(dv_entries, "C701833C", 0.002, testnr);
    tst_double(dv_entries, "8702037F77_2", 0.002, testnr);
    // Both profiles land on the same storage numbers and differ only by the combinable vif they
    // were sent with. A field matcher compares that set exactly, so the points have to keep it.
    tst_combinable(dv_entries, "8702037F77", VIFCombinable::BackwardFlow, false, testnr);
    tst_combinable(dv_entries, "8702037F77_2", VIFCombinable::BackwardFlow, true, testnr);
    // No base time in this telegram, so every point carries an actuality duration instead:
    // the 2 s of the base value plus 8 s per step, i.e. 10, 18, 26 seconds, held as hours here.
    tst_double(dv_entries, "8402747F77", 10.0/3600.0, testnr);
    tst_double(dv_entries, "C402747F77", 18.0/3600.0, testnr);
    tst_double(dv_entries, "8403747F77", 26.0/3600.0, testnr);

    testnr++;
    dv_entries.clear();
    // OMS Spec Vol.2 Annex N (Release E), N.13: TAF7 data with two inverse compact profiles.
    // The base time CD 01 6D E2 03 30 is a Type M date/time behind the LVAR E2h, which
    // EN 13757-3 table 5 defines as a binary value of 2 bytes, not as 226 bytes of text.
    // Every record behind it must therefore still be found.
    tst_parse("2F2F0E026099010000000E823C513000000000CD016DE20330CE0103951900000000"
              "CD01831330410801030507090806040200000000000000000000000103050709080604020000000000000000000000010305070908"
              "CE01833C050300000000"
              "CD0183BC1330410800000000000000000000010305070908060402000000000000000000000001030507090806040200000000000000"
              "C101740302FD971D00002F2F2F2F2F2F2F2F2F2F2F2F2F2F2F", &dv_entries, testnr);
    tst_string(dv_entries, "CD016D", "0330", testnr);
    tst_double(dv_entries, "CE0103", 1.995, testnr);
    tst_double(dv_entries, "CE01833C", 0.305, testnr);
    tst_string(dv_entries, "C10174", "03", testnr);
    // The profile points, Annex N.13 prints them: import 1994, 1991, 1986 Wh, export stays 305 Wh.
    tst_double(dv_entries, "8E02037F77", 1.994, testnr);
    tst_double(dv_entries, "CE02037F77", 1.991, testnr);
    tst_double(dv_entries, "8E03037F77", 1.986, testnr);
    tst_double(dv_entries, "8E02037F77_2", 0.305, testnr);
    // The actuality duration C1 01 74 03 comes after both profiles, still every point gets
    // its own: 3 s plus 8 s spacing per point, point 1 at 11 s, point 46 (storage 49) at 371 s.
    tst_string(dv_entries, "8402747F77", "0B000000", testnr);
    tst_string(dv_entries, "C48801747F77", "73010000", testnr);
    tst_string(dv_entries, "8402747F77_2", "0B000000", testnr);
}

void test_lvar()
{
    // EN 13757-3:2018 table 5.
    struct { int lvar; int len; const char *type; } cases[] = {
        { 0x00,  0, "text" },
        { 0x30, 48, "text" },
        { 0xbf, 191, "text" },
        { 0xc0,  0, "bcd" },
        { 0xc9,  9, "bcd" },
        { 0xca, -1, "reserved" },
        { 0xcf, -1, "reserved" },
        { 0xd0,  0, "negative_bcd" },
        { 0xd9,  9, "negative_bcd" },
        { 0xda, -1, "reserved" },
        { 0xdf, -1, "reserved" },
        { 0xe0,  0, "binary" },
        { 0xe2,  2, "binary" },
        { 0xef, 15, "binary" },
        { 0xf0, 16, "binary" },
        { 0xf4, 32, "binary" },
        { 0xf5, 48, "binary" },
        { 0xf6, 64, "binary" },
        { 0xf7, -1, "reserved" },
        { 0xff, -1, "reserved" },
    };
    for (auto &c : cases)
    {
        int len = lvarLenBytes(c.lvar);
        string type = lvarType(c.lvar);
        if (len != c.len || type != c.type)
        {
            printf("ERROR! lvar %02x expected %d %s but got %d %s\n", c.lvar, c.len, c.type, len, type.c_str());
        }
    }

    // A reserved LVAR leaves the length unknown. The records before it stay, nothing after it is guessed.
    unordered_map<string,pair<int,DVEntry>> dv_entries;
    tst_parse("01FD1705 0D03F7010203 01FD1706", &dv_entries, 1);
    tst_string(dv_entries, "01FD17", "05", 1);
    tst_no_key(dv_entries, "0D03", 1);
    tst_no_key(dv_entries, "01FD17_2", 1);
}

void tst_type_m(const char *hex, bool ok_expected, double seconds_expected)
{
    vector<uchar> bytes;
    hex2bin(hex, &bytes);
    double seconds = 0;
    bool ok = decodeTypeMDuration(bytes, &seconds);
    if (ok != ok_expected || (ok && seconds != seconds_expected))
    {
        printf("ERROR! type m %s expected ok=%d %g s but got ok=%d %g s\n",
               hex, ok_expected, seconds_expected, ok, seconds);
    }
}

void tst_combinable_scale(const char *data, const char *key, double expected, int testnr)
{
    unordered_map<string,pair<int,DVEntry>> dv_entries;
    tst_parse(data, &dv_entries, testnr);
    int offset;
    double value = 0;
    bool ok = extractDVdouble(&dv_entries, key, &offset, &value);
    if (!ok || fabs(value - expected) > fabs(expected) * 1e-12)
    {
        printf("ERROR! combinable scale test %d: got %.12g but expected %.12g for key %s\n", testnr, value, expected, key);
    }
}

void test_combinable_scale()
{
    int exp = 0;
    if (!combinableScaleExponent(0x70, &exp) || exp != -6) printf("ERROR! combinable 70 should scale 10^-6\n");
    if (!combinableScaleExponent(0x77, &exp) || exp != 1) printf("ERROR! combinable 77 should scale 10^1\n");
    if (!combinableScaleExponent(0x7d, &exp) || exp != 3) printf("ERROR! combinable 7d should scale 10^3\n");
    if (combinableScaleExponent(0x78, &exp)) printf("ERROR! combinable 78 is an additive constant, not a scale\n");
    if (combinableScaleExponent(0x3b, &exp)) printf("ERROR! combinable 3b (ForwardFlow) is not a scale\n");

    // The Diehl Hydrus 2.0 high resolution volume, issue #2204: vif 91 is 10^-5 m3
    // and the combinable 71 multiplies with 10^-5, 638618038717 gives 63.8618038717 m3.
    tst_combinable_scale("0E9171178703188663", "0E9171", 63.8618038717, 1);
    // The same value with a binary integer and the factor 10^3 (7d).
    tst_combinable_scale("04937D0A000000", "04937D", 10.0, 2);
    // Without a combinable the vif scale alone is used.
    tst_combinable_scale("04130A000000", "0413", 0.01, 3);
}

void tst_value_to_string(double v, int decimals, const char *expected)
{
    string s = valueToString(v, Unit::M3, decimals);
    if (s != expected)
    {
        printf("ERROR! valueToString(%.17g, %d) gave \"%s\" but expected \"%s\"\n", v, decimals, s.c_str(), expected);
    }
}

void test_value_to_string()
{
    // The default 6 decimals, as std::to_string printed before.
    tst_value_to_string(63.8618038717, 6, "63.861804");
    tst_value_to_string(1.174, 6, "1.174");
    tst_value_to_string(0, 6, "0");
    tst_value_to_string(17, 6, "17");
    tst_value_to_string(-0.002, 6, "-0.002");
    tst_value_to_string(0.0000004, 6, "0");
    tst_value_to_string(123456789.123456789, 6, "123456789.123457");
    tst_value_to_string(std::nan(""), 6, "null");
    // All digits of the Hydrus 2.0 high resolution volume, but no float noise.
    tst_value_to_string(638618038717.0 / 1e10, 15, "63.8618038717");
    tst_value_to_string(0.1 + 0.2, 15, "0.3");
    tst_value_to_string(0.00001, 15, "0.00001");
    // At most 15 significant digits: the decimals are cut when the integer part grows.
    tst_value_to_string(12345678.1234567, 15, "12345678.1234567");
    tst_value_to_string(123456789.1234567, 7, "123456789.123457");
    tst_value_to_string(1e17, 15, "100000000000000000");
    // Fewer decimals than the default.
    tst_value_to_string(9.4170000001, 2, "9.42");
    tst_value_to_string(2.4, 0, "2");
    tst_value_to_string(2.6, 0, "3");
}

void test_type_m()
{
    // EN 13757-3:2018 table A.12, example 2: an event 34.5 s before the transmission,
    // 2 byte timer, resolution 1/256 s.
    tst_type_m("80DD" "50", true, -34.5);
    // OMS Vol.2 Annex N.13 and the Apator TAF7 telegrams: the base time of a compact profile, 3 s.
    tst_type_m("03" "30", true, 3);
    // Resolution 2 s, and 1/32768 s.
    tst_type_m("0A" "10", true, 20);
    tst_type_m("0040" "70", true, 0.5);
    // The start time does not matter for a relative time.
    tst_type_m("03" "B0", true, 3);
    // The most negative count signals "invalid", one above it is a valid value.
    tst_type_m("80" "30", false, 0);
    tst_type_m("81" "30", true, -127);
    // Example 1 is an absolute time, 2013-01-02 01:02:03 UTC, no duration.
    tst_type_m("0B600100" "21", false, 0);
    // A reserved time offset (-15) is no duration either.
    tst_type_m("01" "31", false, 0);
    // No count byte, or more than LVAR EAh allows.
    tst_type_m("30", false, 0);
    tst_type_m("0000000000000000000030", false, 0);

    unordered_map<string,pair<int,DVEntry>> dv_entries;
    int testnr = 1;
    // Example 2 as a data record: a duration, but no date.
    tst_parse("0D6DE380DD50", &dv_entries, testnr);
    tst_double(dv_entries, "0D6D", -34.5, testnr);
    struct tm d;
    int offset;
    if (extractDVdate(&dv_entries, "0D6D", &offset, &d)) printf("ERROR! relative type m gave a date\n");

    testnr++;
    dv_entries.clear();
    // A text of 2 bytes behind the same vif is neither a duration nor a Type G date.
    tst_parse("0D6D020330", &dv_entries, testnr);
    double v;
    if (extractDVdouble(&dv_entries, "0D6D", &offset, &v)) printf("ERROR! text gave a duration\n");
    if (extractDVdate(&dv_entries, "0D6D", &offset, &d)) printf("ERROR! text gave a date\n");
}

void test_ixmlparser()
{
    unordered_map<string,pair<int,DVEntry>> dv_entries;

    int testnr = 1;
    tst_ixmlparse("10351F0400",
                  "decode = total. -hex  = ['A'-'F';'0'-'9']. -byte = hex, hex. -word = byte, byte. -quad = byte, byte, byte, byte. total     = -'10', quad, @DV_0413. DV_0413>dvk=+'0413'.",
                  &dv_entries, testnr);

    tst_double(dv_entries, "0413", 270.133, testnr);
}

void test_devices()
{
    shared_ptr<SerialCommunicationManager> manager = createSerialCommunicationManager(0, false);

    shared_ptr<SerialDevice> serial1 = manager->createSerialDeviceSimulator();

    /*
    shared_ptr<BusDevice> wmbus_im871a = openIM871A("", manager, serial1);
    manager->stop();*/
}

void test_linkmodes()
{
    LinkModeSet cct = parseLinkModes("cct");
    assert(cct.has(LinkMode::CCT));
    assert(cct.hr() == "cct");
    assert(toLinkMode("cct") == LinkMode::CCT);
    assert(isLinkModeOption("--cct") == LinkMode::CCT);
    assert(!strcmp(toString(LinkMode::CCT), "cct"));
    assert(cct.asBits() == CCT_bit);
    assert(countSetBits(cct.asBits()) == 1);
    assert(setupIMSTBusDeviceToReceiveTelegrams(cct) == LINK_MODE_CUSTOM_CT);

    LinkModeSet all;
    all.setAll();
    assert(all.has(LinkMode::CCT));

    LinkModeSet ct = parseLinkModes("c1,t1");
    assert(setupIMSTBusDeviceToReceiveTelegrams(ct) == LINK_MODE_CT);

    /*
    LinkModeCalculationResult lmcr;
    auto manager = createSerialCommunicationManager(0, false);

    auto serial1 = manager->createSerialDeviceSimulator();
    auto serial2 = manager->createSerialDeviceSimulator();
    auto serial3 = manager->createSerialDeviceSimulator();
    auto serial4 = manager->createSerialDeviceSimulator();
    auto serial5 = manager->createSerialDeviceSimulator();

    vector<string> no_meter_shells, no_meter_jsons;
    Detected de;
    SpecifiedDevice sd;
    shared_ptr<BusDevice> wmbus_im871a = openIM871A(de, manager, serial1);
    shared_ptr<BusDevice> wmbus_amb8465 = openAMB8465(de, manager, serial2);
    shared_ptr<BusDevice> wmbus_rtlwmbus = openRTLWMBUS(de, "", false, manager, serial3);
    shared_ptr<BusDevice> wmbus_rawtty = openRawTTY(de, manager, serial4);
    shared_ptr<BusDevice> wmbus_amb3665 = openAMB3665(de, manager, serial5);

    Configuration nometers_config;
    // Check that if no meters are supplied then you must set a link mode.
    lmcr = calculateLinkModes(&nometers_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::NoMetersMustSupplyModes)
    {
        printf("ERROR! Expected failure due to automatic deduction! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test0 OK\n\n");

    nometers_config.default_device_linkmodes.addLinkMode(LinkMode::T1);
    lmcr = calculateLinkModes(&nometers_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::Success)
    {
        printf("ERROR! Expected succcess! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test0.0 OK\n\n");

    Configuration apator_config;
    string apator162 = "apator162";
    vector<string> ids = { "12345678" };
    apator_config.meters.push_back(MeterInfo("", // bus
                                             "m1", // name
                                             MeterDriver::APATOR162, // driver/type
                                             "", // extras
                                             ids, // ids
                                             "", // Key
                                             toMeterLinkModeSet(apator162), // link mode set
                                             0, // baud
                                             no_meter_shells, // shells
                                             no_meter_jsons)); // jsons

    // Check that if no explicit link modes are provided to apator162, then
    // automatic deduction will fail, since apator162 can be configured to transmit
    // either C1 or T1 telegrams.
    lmcr = calculateLinkModes(&apator_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::AutomaticDeductionFailed)
    {
        printf("ERROR! Expected failure due to automatic deduction! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test1 OK\n\n");

    // Check that if we supply the link mode T1 when using an apator162, then
    // automatic deduction will succeeed.
    apator_config.default_device_linkmodes = LinkModeSet();
    apator_config.default_device_linkmodes.addLinkMode(LinkMode::T1);
    apator_config.default_device_linkmodes.addLinkMode(LinkMode::C1);
    lmcr = calculateLinkModes(&apator_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::DongleCannotListenTo)
    {
        printf("ERROR! Expected dongle cannot listen to! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test2 OK\n\n");

    lmcr = calculateLinkModes(&apator_config, wmbus_rtlwmbus.get());
    if (lmcr.type != LinkModeCalculationResultType::Success)
    {
        printf("ERROR! Expected success! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test3 OK\n\n");

    Configuration multical21_and_supercom587_config;
    string multical21 = "multical21";
    string supercom587 = "supercom587";

    multical21_and_supercom587_config.meters.push_back(MeterInfo("", "m1", MeterDriver::MULTICAL21, "", ids, "",
                                                                 toMeterLinkModeSet(multical21),
                                                                 0,
                                                                 no_meter_shells,
                                                                 no_meter_jsons));
    multical21_and_supercom587_config.meters.push_back(MeterInfo("", "m2", MeterDriver::UNKNOWN, "supercom587", ids, "",
                                                                 toMeterLinkModeSet(supercom587),
                                                                 0,
                                                                 no_meter_shells,
                                                                 no_meter_jsons));

    // Check that meters that transmit on two different link modes cannot be listened to
    // at the same time using im871a.
    lmcr = calculateLinkModes(&multical21_and_supercom587_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::AutomaticDeductionFailed)
    {
        printf("ERROR! Expected failure due to automatic deduction! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test4 OK\n\n");

    // Explicitly set T1
    multical21_and_supercom587_config.default_device_linkmodes = LinkModeSet();
    multical21_and_supercom587_config.default_device_linkmodes.addLinkMode(LinkMode::T1);
    lmcr = calculateLinkModes(&multical21_and_supercom587_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::MightMissTelegrams)
    {
        printf("ERROR! Expected might miss telegrams! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test5 OK\n\n");

    // Explicitly set N1a, but the meters transmit on C1 and T1.
    multical21_and_supercom587_config.default_device_linkmodes = LinkModeSet();
    multical21_and_supercom587_config.default_device_linkmodes.addLinkMode(LinkMode::N1a);
    lmcr = calculateLinkModes(&multical21_and_supercom587_config, wmbus_im871a.get());
    if (lmcr.type != LinkModeCalculationResultType::MightMissTelegrams)
    {
        printf("ERROR! Expected no meter can be heard! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test6 OK\n\n");

    // Explicitly set N1a, but it is an amber dongle.
    multical21_and_supercom587_config.default_device_linkmodes = LinkModeSet();
    multical21_and_supercom587_config.default_device_linkmodes.addLinkMode(LinkMode::N1a);
    lmcr = calculateLinkModes(&multical21_and_supercom587_config, wmbus_amb8465.get());
    if (lmcr.type != LinkModeCalculationResultType::DongleCannotListenTo)
    {
        printf("ERROR! Expected dongle cannot listen to! Got instead:\n%s\n", lmcr.msg.c_str());
    }
    debug("test7 OK\n\n");

    manager->stop();
    */
}

void test_valid_match_expression(string s, bool expected)
{
    bool b = isValidSequenceOfAddressExpressions(s);
    if (b == expected) return;
    if (expected == true)
    {
        printf("ERROR! Expected \"%s\" to be valid! But it was not!\n", s.c_str());
    }
    else
    {
        printf("ERROR! Expected \"%s\" to be invalid! But it was reported as valid!\n", s.c_str());
    }
}

void test_does_id_match_expression(string id, string mes, bool expected, bool expected_uw)
{
    Address a;
    a.id = id;
    vector<Address> as;
    as.push_back(a);
    vector<AddressExpression> expressions = splitAddressExpressions(mes);
    bool uw = false;
    bool b = doesTelegramMatchExpressions(as, expressions, &uw);
    if (b != expected)
    {
        if (expected == true)
        {
            printf("ERROR! Expected \"%s\" to match \"%s\" ! But it did not!\n", id.c_str(), mes.c_str());
        }
        else
        {
            printf("ERROR! Expected \"%s\" to NOT match \"%s\" ! But it did!\n", id.c_str(), mes.c_str());
        }
    }
    if (expected_uw != uw)
    {
        printf("ERROR! Matching \"%s\" \"%s\" and expecte used_wildcard %d but got %d!\n",
               id.c_str(), mes.c_str(), expected_uw, uw);
    }
}

void test_ids()
{
    test_valid_match_expression("12345678", true);
    test_valid_match_expression("*", true);
    test_valid_match_expression("!12345678", true);
    test_valid_match_expression("12345*", true);
    test_valid_match_expression("!123456*", true);

    test_valid_match_expression("1234567", false);
    test_valid_match_expression("", false);
    test_valid_match_expression("z1234567", false);
    test_valid_match_expression("123456789", false);
    test_valid_match_expression("!!12345678", false);
    test_valid_match_expression("12345678*", false);
    test_valid_match_expression("**", false);
    test_valid_match_expression("123**", false);

    test_valid_match_expression("2222*,!22224444", true);

    test_does_id_match_expression("12345678", "12345678", true, false);
    test_does_id_match_expression("12345678", "*", true, true);
    test_does_id_match_expression("12345678", "2*", false, false);

    test_does_id_match_expression("12345678", "*,!2*", true, true);

    test_does_id_match_expression("22222222", "22*,!22222222", false, false);
    test_does_id_match_expression("22222223", "22*,!22222222", true, true);
    test_does_id_match_expression("22222223", "*,!22*", false, false);
    test_does_id_match_expression("12333333", "123*,!1234*,!1235*,!1236*", true, true);
    test_does_id_match_expression("12366666", "123*,!1234*,!1235*,!1236*", false, false);
    test_does_id_match_expression("11223344", "22*,33*,44*,55*", false, false);
    test_does_id_match_expression("55223344", "22*,33*,44*,55*", true, true);

    test_does_id_match_expression("78563413", "78563412,78563413", true, false);
    test_does_id_match_expression("78563413", "*,!00156327,!00048713", true, true);

    // Some meters have hex digits in the id. The case of the digits in the expression must not matter.
    test_does_id_match_expression("004444dd", "004444dd", true, false);
    test_does_id_match_expression("004444dd", "004444DD", true, false);
    test_does_id_match_expression("004444dd", "004444D*", true, true);
    test_does_id_match_expression("004444dd", "*,!004444DD", false, false);
    test_does_id_match_expression("004444dd", "004444DE", false, false);
}

void tst_address(string s, bool valid,
                 string id, bool has_wildcard,
                 string mfct,
                 uchar version,
                 uchar type,
                 bool mbus_primary,
                 bool filter_out)
{
    AddressExpression a;
    bool ok = a.parse(s);

    if (ok != valid)
    {
        printf("Expected parse of address \"%s\" to return %s, but returned %s\n",
               s.c_str(),
               valid?"valid":"bad", ok?"valid":"bad");
    }
    if (ok)
    {
        string smfct = manufacturerFlag(a.mfct);
        if (id != a.id ||
            has_wildcard != a.has_wildcard ||
            mfct != smfct ||
            version != a.version ||
            type != a.type ||
            mbus_primary != a.mbus_primary ||
            filter_out != a.filter_out)
        {
            printf("Expected parse of address \"%s\" to return\n"
                   "(id=%s haswild=%d mfct=%s version=%02x type=%02x mbus=%d negt=%d)\n"
                   "but got\n"
                   "(id=%s haswild=%d mfct=%s version=%02x type=%02x mbus=%d negt=%d)\n",
                   s.c_str(),
                   id.c_str(),
                   has_wildcard,
                   mfct.c_str(),
                   version,
                   type,
                   mbus_primary,
                   filter_out,
                   a.id.c_str(),
                   a.has_wildcard,
                   smfct.c_str(),
                   a.version,
                   a.type,
                   a.mbus_primary,
                   a.filter_out);
        }
    }
}

void tst_address_match(string expr, string id, uint16_t m, uchar v, uchar t, bool match, bool filter_out)
{
    AddressExpression e;
    bool ok = e.parse(expr);
    assert(ok);

    bool test = e.match(id, m, v, t);

    if (test != match)
    {
        printf("Expected address %s %04x %02x %02x to %smatch expression %s\n",
               id.c_str(),
               m, v, t,
               match?"":"not ",
               expr.c_str());
    }
    if (match && e.filter_out != filter_out)
    {
        printf("Expected %s from match expression %s\n",
               filter_out?"FILTERED OUT":"NOT filtered",
               expr.c_str());
    }
}

void tst_telegram_match(string addresses, string expressions, bool match, bool uw)
{
    vector<AddressExpression> exprs = splitAddressExpressions(expressions);
    vector<AddressExpression> as = splitAddressExpressions(addresses);
    vector<Address> addrs;

    for (auto &ad : as)
    {
        Address a;
        a.id = ad.id;
        a.mfct = ad.mfct;
        a.version = ad.version;
        a.type = ad.type;

        addrs.push_back(a);
    }

    bool used_wildcard = false;
    bool m = doesTelegramMatchExpressions(addrs, exprs, &used_wildcard);

    if (m != match)
    {
        printf("Expected addresses %s to %smatch expressions %s\n",
               addresses.c_str(),
               match?"":"NOT ",
               expressions.c_str());
    }
    if (uw != used_wildcard)
    {
        printf("Expected addresses %s from match expression %s %susing wildcard\n",
               addresses.c_str(),
               expressions.c_str(),
               uw?"":"NOT ");
    }
}

void test_addresses()
{
    tst_address("12345678",
                true,
                "12345678", // id
                false, // has wildcard
                "___", // mfct
                0xff, // type
                0xff,  // version
                false, // mbus primary found
                false // negate test
        );
    tst_address("123k45678", false, "", false, "", 0xff, 0xff, false, false);
    tst_address("1234", false, "", false, "", 0xff, 0xff, false, false);
    tst_address("p0", true, "p0", false, "___", 0xff, 0xff, true, false);
    tst_address("p250", true, "p250", false, "___", 0xff, 0xff, true, false);
    tst_address("p251", false, "", false, "", 0xff, 0xff, false, false);
    tst_address("p0.M=PII.V=01.T=1b", true, "p0", false, "PII", 0x01, 0x1b, true, false);
    tst_address("p123.V=11.M=FOO.T=ff", true, "p123", false, "FOO", 0x11, 0xff, true, false);
    tst_address("p123.M=FOO", true, "p123", false, "FOO", 0xff, 0xff, true, false);
    tst_address("p123.M=FOO.V=33", true, "p123", false, "FOO", 0x33, 0xff, true, false);
    tst_address("p123.T=33", true, "p123", false, "___", 0xff, 0x33, true, false);
    tst_address("p1.V=33", true, "p1", false, "___", 0x33, 0xff, true, false);
    tst_address("p16.M=BAR", true, "p16", false, "BAR", 0xff, 0xff, true, false);

    tst_address("12345678.M=ABB.V=66.T=16", true, "12345678",  false, "ABB", 0x66, 0x16, false, false);
    tst_address("!12345678.M=ABB.V=66.T=16", true, "12345678", false, "ABB", 0x66, 0x16, false, true);
    tst_address("!*.M=ABB", true, "*", true, "ABB", 0xff, 0xff, false, true);
    tst_address("!*.V=66.T=06", true, "*", true, "___", 0x66, 0x06, false, true);

    tst_address("12*", true, "12*", true, "___", 0xff, 0xff, false, false);
    tst_address("!1234567*", true, "1234567*", true, "___", 0xff, 0xff, false, true);

    // The id is stored with lower case hex digits.
    tst_address("004444DD.M=APT", true, "004444dd", false, "APT", 0xff, 0xff, false, false);
    tst_address("004444DD14860303", true, "004444dd", false, "APT", 0x03, 0x03, false, false);

    tst_address_match("12345678", "12345678", 1, 1, 1, true, false);
    tst_address_match("12345678.M=ABB.V=77", "12345678", MANUFACTURER_ABB, 0x77, 88, true, false);
    tst_address_match("1*.V=77", "12345678", MANUFACTURER_ABB, 0x77, 1, true, false);
    tst_address_match("12345678.M=ABB.V=67.T=06", "12345678", MANUFACTURER_ABB, 0x67, 0x06, true, false);
    tst_address_match("12345678.M=ABB.V=67.T=06", "12345678", MANUFACTURER_ABB, 0x68, 0x06, false, false);
    tst_address_match("12345678.M=ABB.V=67.T=06", "12345678", MANUFACTURER_ABB, 0x67, 0x07, false, false);
    tst_address_match("12345678.M=ABB.V=67.T=06", "12345678", MANUFACTURER_ABB+1, 0x67, 0x06, false, false);
    tst_address_match("12345678.M=ABB.V=67.T=06", "12345677", MANUFACTURER_ABB, 0x67, 0x06, false, false);

    // Some meters set the top bit of the manufacturer field, eg 0x8614 instead of 0x0614 for APT.
    // M=APT matches both, but M=1486 (the bytes in the telegram) matches only with the top bit set.
    tst_address_match("004444DD.M=APT", "004444dd", MANUFACTURER_APT, 3, 3, true, false);
    tst_address_match("004444DD.M=APT", "004444dd", MANUFACTURER_APT | 0x8000, 3, 3, true, false);
    tst_address_match("!*.M=APT", "004444dd", MANUFACTURER_APT | 0x8000, 3, 3, true, true);
    tst_address_match("*.M=APA", "004444dd", MANUFACTURER_APT | 0x8000, 3, 3, false, false);
    tst_address_match("*.M=1486", "004444dd", MANUFACTURER_APT | 0x8000, 3, 3, true, false);
    tst_address_match("*.M=1486", "004444dd", MANUFACTURER_APT, 3, 3, false, false);

    // Now verify filter out ! character. The filter out does notchange the test. It is still the same
    // test, but the match will be used as a filter out. Ie if the match triggers, then the telegram will be filtered out.
    tst_address_match("!12345678", "12345677", 1, 1, 1, false, false);
    tst_address_match("!*.M=ABB", "99999999", MANUFACTURER_ABB, 1, 1, true, true);
    tst_address_match("*.M=ABB", "99999999", MANUFACTURER_ABB, 1, 1, true, false);

    // Test that both id wildcard matches and the version.
    tst_address_match("9*.V=06", "99999999", MANUFACTURER_ABB, 0x06, 1, true, false);
    tst_address_match("9*.V=06", "89999999", MANUFACTURER_ABB, 0x06, 1, false, false);
    tst_address_match("9*.V=06", "99999999", MANUFACTURER_ABB, 0x07, 1, false, false);
    tst_address_match("9*.V=06", "89999999", MANUFACTURER_ABB, 0x07, 1, false, false);

    // Test the same, expect same answers but check that filtered out is set.
    tst_address_match("!9*.V=06", "99999999", MANUFACTURER_ABB, 0x06, 1, true, true);
    tst_address_match("!9*.V=06", "89999999", MANUFACTURER_ABB, 0x06, 1, false, true);
    tst_address_match("!9*.V=06", "99999999", MANUFACTURER_ABB, 0x07, 1, false, true);
    tst_address_match("!9*.V=06", "89999999", MANUFACTURER_ABB, 0x07, 1, false, true);

    tst_telegram_match("12345678", "12345678", true, false);
    tst_telegram_match("11111111,22222222", "12345678,22*", true, true);
    tst_telegram_match("11111111,22222222", "12345678,22222222", true, false);
    tst_telegram_match("11111111.M=KAM,22222222.M=PII", "11111111.M=KAM", true, false);
    tst_telegram_match("11111111.M=KAF", "11111111.M=KAM", false, false);

    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAM", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAF", false, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAM", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.V=1b", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.T=16", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAM.T=16", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAM.V=1b", true, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.T=16.V=1b", true, false);

    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAL", false, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.V=1c", false, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.T=17", false, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAM.T=17", false, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.M=KAL.V=1b", false, false);
    tst_telegram_match("11111111.M=KAM.V=1b.T=16", "11111111.T=17.V=1b", false, false);

    // Test * matches both 11111111 and 2222222 but the only the 111111 matches the filter out V=1b.
    // Verify that the filter out !1*.V=1b will override successfull match (with no filter out) * for 22222222.
    tst_telegram_match("11111111.M=KAM.V=1b.T=16,22222222.M=XXX.V=aa.T=99", "*,!1*.V=1b", false, true);
}

void eq(string a, string b, const char *tn)
{
    if (a != b)
    {
        printf("ERROR in test %s expected \"%s\" to be equal to \"%s\"\n", tn, a.c_str(), b.c_str());
    }
}

void eqn(int a, int b, const char *tn)
{
    if (a != b)
    {
        printf("ERROR in test %s expected %d to be equal to %d\n", tn, a, b);
    }
}

void test_kdf()
{
    vector<uchar> key;
    vector<uchar> input;
    vector<uchar> mac;

    hex2bin("2b7e151628aed2a6abf7158809cf4f3c", &key);
    mac.resize(16);

    AES_CMAC(safeButUnsafeVectorPtr(key),
             safeButUnsafeVectorPtr(input), 0,
             safeButUnsafeVectorPtr(mac));
    string s = bin2hex(mac);
    string ex = "BB1D6929E95937287FA37D129B756746";
    if (s != ex)
    {
        printf("ERROR in aes-cmac expected \"%s\" but got \"%s\"\n", ex.c_str(), s.c_str());
    }


    input.clear();
    hex2bin("6bc1bee22e409f96e93d7e117393172a", &input);
    AES_CMAC(safeButUnsafeVectorPtr(key),
             safeButUnsafeVectorPtr(input), 16,
             safeButUnsafeVectorPtr(mac));
    s = bin2hex(mac);
    ex = "070A16B46B4D4144F79BDD9DD04A287C";

    if (s != ex)
    {
        printf("ERROR in aes-cmac expected \"%s\" but got \"%s\"\n", ex.c_str(), s.c_str());
    }
}

void test_aes_ccm_tag()
{
    // Worked examples N.2.6 and N.5 from the OMS spec (security profile D,
    // security mode 10), using the Kenc given in the spec.
    vector<uchar> key;
    vector<uchar> nonce;
    vector<uchar> aad;
    vector<uchar> pt;

    hex2bin("ECCF39D475D730B8284FDFDC1995D52F", &key);

    hex2bin("93157856341233030000000AB3", &nonce);
    hex2bin("7A7500112A1001", &aad);
    hex2bin("0C1427048502046D32371F1502FD170000", &pt);
    vector<uchar> tag = compute_TPL_AES_CCM_tag(key, safeButUnsafeVectorPtr(nonce), aad, pt, 8);
    string s = bin2hex(tag);
    string ex = "5AF7883A5B5A7FD6";
    if (s != ex)
    {
        printf("ERROR in aes-ccm-tag expected \"%s\" but got \"%s\"\n", ex.c_str(), s.c_str());
    }
    assert(s == ex);

    nonce.clear();
    aad.clear();
    pt.clear();
    hex2bin("A73D7856341201070000000AB3", &nonce);
    hex2bin("7A0500492A1001", &aad);
    hex2bin("0C1379194100026CB2184C139432380082046C81118C0413905234008D04931F23FBFE60260039390034310068340010420078310010540030180086190064240003410002FD170000", &pt);
    tag = compute_TPL_AES_CCM_tag(key, safeButUnsafeVectorPtr(nonce), aad, pt, 8);
    s = bin2hex(tag);
    ex = "E41370F8741B9D99";
    if (s != ex)
    {
        printf("ERROR in aes-ccm-tag expected \"%s\" but got \"%s\"\n", ex.c_str(), s.c_str());
    }
    assert(s == ex);
}

void testp(time_t now, string period, bool expected)
{
    bool rc = isInsideTimePeriod(now, period);

    char buf[256];
    struct tm now_tm {};
    localtime_r(&now, &now_tm);
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M %A", &now_tm);
    string nows = buf;

    if (expected == true && rc == false)
    {
        printf("ERROR in period test is \"%s\" in period \"%s\"? Expected true but got false!\n", nows.c_str(), period.c_str());
    }
    if (expected == false && rc == true)
    {
        printf("ERROR in period test is \"%s\" in period \"%s\"? Expected false but got true!\n", nows.c_str(), period.c_str());
    }
}

void test_periods()
{
    // 3600*24*7+3600 means 1970-01-08 01:00 Thursday in Greenwich.
    // However your local time is adjusted with your timezone.
    // Get your timezone offset tm_gmtoff into the value.
    time_t t = 3600*24*7+3600;
    struct tm value {};
    localtime_r(&t, &value);

    // if tm_gmtoff is zero, then we are in Greenwich!
    // if tm_gmtoff is 3600 then we are in Stockholm!

    t -= value.tm_gmtoff;

    // We have now adjusted the t so that it should be thursday at 1 am.
    // The following test should therefore work inependently on
    // where in the world this test is run.
    testp(t, "mon-sun(00-23)", true);
    testp(t, "mon(00-23)", false);
    testp(t, "thu-fri(01-01)", true);
    testp(t, "mon-wed(00-23),thu(02-23),fri-sun(00-23)", false);
    testp(t, "mon-wed(00-23),thu(01-23),fri-sun(00-23)", true);
    testp(t, "thu(00-00)", false);
    testp(t, "thu(01-01)", true);
}

void testd(string arg, bool xok, string xalias, string xfile, string xtype, string xid, string xextras,
           string xfq, string xbps, string xlm, string xcmd)
{
    SpecifiedDevice d;
    bool ok = d.parse(arg);
    if (ok != xok)
    {
        printf("ERROR in device parse test \"%s\" expected %s but got %s\n", arg.c_str(), xok?"OK":"FALSE", ok?"OK":"FALSE");
        return;
    }
    if (ok == false) return;

    if (d.bus_alias != xalias ||
        d.file != xfile ||
        toString(d.type) != xtype ||
        d.id != xid ||
        d.extras != xextras ||
        d.fq != xfq ||
        d.bps != xbps ||
        d.linkmodes.hr() != xlm ||
        d.command != xcmd)
    {
        printf("ERROR in bus device parsing parts \"%s\" - got\n"
               "alias: \"%s\", file: \"%s\", type: \"%s\", id: \"%s\", extras: \"%s\", fq: \"%s\", bps: \"%s\", lm: \"%s\", cmd: \"%s\"\n"
               "but expected:\n"
               "alias: \"%s\", file: \"%s\", type: \"%s\", id: \"%s\", extras: \"%s\", fq: \"%s\", bps: \"%s\", lm: \"%s\", cmd: \"%s\"\n",

               arg.c_str(),
               d.bus_alias.c_str(),
               d.file.c_str(),
               toString(d.type),
               d.id.c_str(),
               d.extras.c_str(),
               d.fq.c_str(),
               d.bps.c_str(),
               d.linkmodes.hr().c_str(),
               d.command.c_str(),

               xalias.c_str(),
               xfile.c_str(),
               xtype.c_str(),
               xid.c_str(),
               xextras.c_str(),
               xfq.c_str(),
               xbps.c_str(),
               xlm.c_str(),
               xcmd.c_str());

    }
}

void test_device_parsing()
{
    testd("Bus_4711=/dev/ttyUSB0:im871a[12345678]:9600:868.95M:c1,t1", true,
          "Bus_4711", // alias
          "/dev/ttyUSB0", // file
          "im871a", // type
          "12345678", // id
          "", // extras
          "868.95M", // fq
          "9600", // bps
          "t1,c1", // linkmodes
          ""); // command

    testd("/dev/ttyUSB0:im871a:c1", true,
          "", // alias
          "/dev/ttyUSB0", // file
          "im871a", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "c1", // linkmodes
          ""); // command

    testd("im871a[12345678]:c1", true,
          "", // alias
          "", // file
          "im871a", // type
          "12345678", // id
          "", // extras
          "", // fq
          "", // bps
          "c1", // linkmodes
          ""); // command

    testd("im871a(track=7,pi=3.14):c1", true,
          "", // alias
          "", // file
          "im871a", // type
          "", // id
          "track=7,pi=3.14", // extras
          "", // fq
          "", // bps
          "c1", // linkmodes
          ""); // command

    testd("rtlwmbus:c1,t1:CMD(gurka)", true,
          "", // alias
          "", // file
          "rtlwmbus", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "t1,c1", // linkmodes
          "gurka"); // command

    testd("rtlwmbus[plast]:c1,t1", true,
          "", // alias
          "", // file
          "rtlwmbus", // type
          "plast", // id
          "", // extras
          "", // fq
          "", // bps
          "t1,c1", // linkmodes
          ""); // command

    testd("ANTENNA1=rtlwmbus[plast](ppm=5):c1,t1", true,
          "ANTENNA1", // alias
          "", // file
          "rtlwmbus", // type
          "plast", // id
          "ppm=5", // extras
          "", // fq
          "", // bps
          "t1,c1", // linkmodes
          ""); // command

    testd("stdin:rtlwmbus", true,
          "", // alias
          "stdin", // file
          "rtlwmbus", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "none", // linkmodes
          ""); // command

    testd("/dev/ttyUSB0:rawtty:9600", true,
          "", // alias
          "/dev/ttyUSB0", // file
          "rawtty", // type
          "", // id
          "", // extras
          "", // fq
          "9600", // bps
          "none", // linkmodes
          ""); // command

    // testinternals must be run from a location where
    // there is a Makefile.
    testd("Makefile:simulation", true,
          "", // alias
          "Makefile", // file
          "simulation", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "none", // linkmodes
          ""); // command

    testd("auto:c1,t1", true,
          "", // alias
          "", // file
          "auto", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "t1,c1", // linkmodes
          ""); // command

    testd("auto:Makefile:c1,t1", false,
          "", // alias
          "", // file
          "", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "none", // linkmodes
          ""); // command

    testd("Vatten", false,
          "", // alias
          "", // file
          "", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "none", // linkmodes
          ""); // command

    testd("main=/dev/ttyUSB0:mbus:2400", true,
          "main", // alias
          "/dev/ttyUSB0", // file
          "mbus", // type
          "", // id
          "", // extras
          "", // fq
          "2400", // bps
          "none", // linkmodes
          ""); // command

    // Support : inside the command.
    testd("cul:c1:CMD(socat TCP:CUNO:2323 STDIO)", true,
          "", // alias
          "", // file
          "cul", // type
          "", // id
          "", // extras
          "", // fq
          "", // bps
          "c1", // linkmodes
          "socat TCP:CUNO:2323 STDIO"); // command
}

void test_month(int y, int m, int day, int mdiff, string from, string to)
{
    struct tm date {};
    date.tm_year  = y-1900;
    date.tm_mon   = m-1;
    date.tm_mday  = day;

    string s = strdate(&date);

    struct tm d;
    d = date;
    addMonths(&d, mdiff);

    string os = strdate(&d);

    if (s != from ||
        os != to)
    {
        printf("ERROR! Expected %s + %d months should be %s\n"
               "But got %s != %s\n",
               from.c_str(), mdiff, to.c_str(),
               s.c_str(), os.c_str());
    }
}

void test_months()
{
    test_month(2020,12,31, 2, "2020-12-31", "2021-02-28");
    test_month(2020,12,31,-10, "2020-12-31", "2020-02-29");
    test_month(2021,01,31,-1,  "2021-01-31", "2020-12-31");
    test_month(2021,01,31,-2,  "2021-01-31", "2020-11-30");
    test_month(2021,01,31,-24, "2021-01-31", "2019-01-31");
    test_month(2021,01,31, 24, "2021-01-31", "2023-01-31");
    test_month(2021,01,31, 22, "2021-01-31", "2022-11-30");

    // 2020 was a leap year.
    test_month(2021,02,28, -12, "2021-02-28", "2020-02-29");
    // 2000 was a leap year %100=0 but %400=0 overrides.
    test_month(2001,02,28, -12, "2001-02-28", "2000-02-29");
    // 2100 is not a leap year since %100=0 and not overriden %400 != 0.
    test_month(2000,02,29, 12*100, "2000-02-29", "2100-02-28");
}

void test_year(int y, int m, int day, int ydiff, string from, string to)
{
    struct tm date {};
    date.tm_year  = y-1900;
    date.tm_mon   = m-1;
    date.tm_mday  = day;

    string s = strdate(&date);

    struct tm d;
    d = date;
    addYears(&d, ydiff);

    string os = strdate(&d);

    if (s != from ||
        os != to)
    {
        printf("ERROR! Expected %s + %d years should be %s\n"
               "But got %s != %s\n",
               from.c_str(), ydiff, to.c_str(),
               s.c_str(), os.c_str());
    }
}


void test_years()
{
    test_year(2020,12,31, 2, "2020-12-31", "2022-12-31");
    test_year(2020,12,31, -2, "2020-12-31", "2018-12-31");
    test_year(1900,01,01, 222, "1900-01-01", "2122-01-01");
    // 2020 was a leap year.
    test_year(2021,02,28, -1, "2021-02-28", "2020-02-29");
    // 2000 was a leap year %100=0 but %400=0 overrides.
    test_year(2001,02,28, -1, "2001-02-28", "2000-02-29");
    // 2100 is not a leap year since %100=0 and not overriden %400 != 0.
    test_year(2000,02,29, 100, "2000-02-29", "2100-02-28");
}

// Vatten    multical21:BUS1:c1 12345678 KEY
// Tempmeter piigth(info=123):BUS2:2400   0        NOKEY

void testm(string arg, bool xok,
           string xdriver, string xextras, string xbus, string xbps, string xlm)
{
    MeterInfo mi;
    bool ok = mi.parse("", arg, "12345678", "");
    if (ok != xok)
    {
        printf("ERROR in meter parse test \"%s\" expected %s but got %s\n", arg.c_str(), xok?"OK":"FALSE", ok?"OK":"FALSE");
        return;
    }
    if (ok == false) return;

    bool driver_ok = mi.driverName().str() == xdriver;
    bool extras_ok = mi.extras == xextras;
    bool bus_ok = mi.bus == xbus;
    bool bps_ok = to_string(mi.bps) == xbps;
    bool link_modes_ok =  mi.link_modes.hr() == xlm;

    if (!driver_ok || !extras_ok || !bus_ok || !bps_ok || !link_modes_ok)
    {
        printf("ERROR in meterc parsing parts \"%s\" got\n"
               "driver: \"%s\", extras: \"%s\", bus: \"%s\", bbps: \"%s\", linkmodes: \"%s\"\n"
               "but expected\n"
               "driver: \"%s\", extras: \"%s\", bus: \"%s\", bbps: \"%s\", linkmodes: \"%s\"\n",

               arg.c_str(),

               mi.driverName().str().c_str(),
               mi.extras.c_str(),
               mi.bus.c_str(),
               to_string(mi.bps).c_str(),
               mi.link_modes.hr().c_str(),

               xdriver.c_str(),
               xextras.c_str(),
               xbus.c_str(),
               xbps.c_str(),
               xlm.c_str()
            );
    }
}

void testc(string file, string file_content,
    string xdriver, string xextras, string xbus, string xbps, string xlm)
{
    MeterInfo mi;
    Configuration c;

    vector<char> meter_conf(file_content.begin(), file_content.end());
    meter_conf.push_back('\n');

    parseMeterConfig(&c, meter_conf, file);

    assert(c.meters.size() > 0);

    mi = c.meters.back();

    if (mi.driverName().str() != xdriver ||
        mi.extras != xextras ||
        mi.bus != xbus ||
        to_string(mi.bps) != xbps ||
        mi.link_modes.hr() != xlm)
    {
        printf("ERROR in meterc parsing parts \"%s\" got\n"
               "driver: \"%s\", extras: \"%s\", bus: \"%s\", bbps: \"%s\", linkmodes: \"%s\"\n"
               "but expected\n"
               "driver: \"%s\", extras: \"%s\", bus: \"%s\", bbps: \"%s\", linkmodes: \"%s\"\n",

               file.c_str(),

               mi.driverName().str().c_str(),
               mi.extras.c_str(),
               mi.bus.c_str(),
               to_string(mi.bps).c_str(),
               mi.link_modes.hr().c_str(),

               xdriver.c_str(),
               xextras.c_str(),
               xbus.c_str(),
               xbps.c_str(),
               xlm.c_str()
            );
        assert(0); // Fail the test hard, a printed error is not enough.
    }
}

void test_meters()
{
    string config_content;

    testm("piigth:BUS1:2400", true,
          "piigth", // driver
          "", // extras
          "BUS1", // bus
          "2400", // bps
          "none"); // linkmodes

    testm("c5isf:MAINO:9600:mbus", true,
          "c5isf", // driver
          "", // extras
          "MAINO", // bus
          "9600", // bps
          "mbus"); // linkmodes

    testm("c5isf:DONGLE:t1", true,
          "c5isf", // driver
          "", // extras
          "DONGLE", // bus
          "0", // bps
          "t1"); // linkmodes

    testm("c5isf:t1,c1,mbus", true,
          "c5isf", // driver
          "", // extras
          "", // bus
          "0", // bps
          "mbus,t1,c1"); // linkmodes

    /*
    config_content =
        "name=test\n"
        "driver=piigth:BUS1:2400:mbus\n"
        "id=01234567\n";

    testc("meter/piigth:BUS1:2400", config_content,
          "piigth", // driver
          "", // extras
          "BUS1", // bus
          "2400", // bps
          "mbus"); // linkmodes)
    */

    testm("multical21:c1", true,
          "kamwater", // driver
          "", // extras
          "", // bus
          "0", // bps
          "c1"); // linkmodes

    config_content =
        "name=test\n"
        "driver=multical21:c1\n"
        "id=01234567\n";
    testc("meter/multical21:c1", config_content,
          "kamwater", // driver
          "", // extras
          "", // bus
          "0", // bps
          "c1"); // linkmodes)

    // The bus key in the meter file sets the bus alias for the meter.
    config_content =
        "name=test\n"
        "driver=multical21:c1\n"
        "id=01234567\n"
        "bus=BUS1\n";
    testc("meter/buskey", config_content,
          "kamwater", // driver
          "", // extras
          "BUS1", // bus
          "0", // bps
          "c1"); // linkmodes)

    // The bus key overrides a bus in the driver string.
    config_content =
        "name=test\n"
        "driver=piigth:BUS2:2400:mbus\n"
        "id=01234567\n"
        "bus=BUS1\n";
    testc("meter/buskey-override", config_content,
          "piigth", // driver
          "", // extras
          "BUS1", // bus
          "2400", // bps
          "mbus"); // linkmodes)


    testm("unknown(offset=162)", true,
          "unknown", // driver
          "offset=162", // extras
          "", // bus
          "0", // bps
          "none"); // linkmodes

    config_content =
        "name=test\n"
        "driver=unknown(offset=99)\n"
        "id=01234567\n"
        "key=00000000000000000000000000000000\n";
    testc("meter/apatortest", config_content,
          "unknown", // driver
          "offset=99", // extras
          "", // bus
          "0", // bps
          "none"); // linkmodes)

}

void tests(string arg, bool expect, LinkMode link_mode, TelegramFormat format, string bus, string content)
{
    SendBusContent sbc;
    bool rc = sbc.parse(arg);
    if (rc != expect && rc == false)
    {
        printf("ERROR could not parse send bus content \"%s\"\n", arg.c_str());
        return;
    }
    if (rc != expect && rc == true)
    {
        printf("ERROR could parse send bus content \"%s\" but expected failure!\n", arg.c_str());
        return;
    }

    if (expect == false && rc == false) return; // It failed, which was expected.

    if (sbc.link_mode != link_mode ||
        sbc.format != format ||
        sbc.bus != bus ||
        sbc.content != content)
    {
        printf("ERROR in parsing send bus content \"%s\"\n"
               "got      (link_mode: %s format: %s bus: %s, data: %s)\n"
               "expected (link_mode: %s format: %s bus: %s, data: %s)\n", arg.c_str(),
               toString(sbc.link_mode), toString(sbc.format), sbc.bus.c_str(), sbc.content.c_str(),
               toString(link_mode), toString(format), bus.c_str(), content.c_str());
    }
}

void test_sbc()
{
    tests("send:t1:wmbus_c_field:BUS1:11223344", true,
          LinkMode::T1,
          TelegramFormat::WMBUS_C_FIELD,
          "BUS1", // bus
          "11223344"); // content

    tests("send:c1:wmbus_ci_field:alfa:11", true,
          LinkMode::C1,
          TelegramFormat::WMBUS_CI_FIELD,
          "alfa", // bus
          "11"); // content

    tests("send:t2:wmbus_c_field:OUTBUS:1122334455", true,
          LinkMode::T2,
          TelegramFormat::WMBUS_C_FIELD,
          "OUTBUS", // bus
          "1122334455"); // content

    tests("alfa:t1", false, LinkMode::UNKNOWN, TelegramFormat::UNKNOWN, "", "");
    tests("send", false, LinkMode::UNKNOWN, TelegramFormat::UNKNOWN, "", "");
    tests("send:::::::::::", false, LinkMode::UNKNOWN, TelegramFormat::UNKNOWN, "", "");
    tests("send:foo", false, LinkMode::UNKNOWN, TelegramFormat::UNKNOWN, "", "");
    tests("send:t2:wmbus_c_field:OUT:", false, LinkMode::UNKNOWN, TelegramFormat::UNKNOWN, "", "");
    tests("send:t2:wmbus_c_field:OUT:1", false, LinkMode::UNKNOWN, TelegramFormat::UNKNOWN, "", "");

    tests("send:mbus:mbus_short_frame:out:5b00", true,
          LinkMode::MBUS,
          TelegramFormat::MBUS_SHORT_FRAME,
          "out", // bus
          "5b00"); // content

    tests("send:mbus:mbus_long_frame:mbus2:1122334455", true,
          LinkMode::MBUS,
          TelegramFormat::MBUS_LONG_FRAME,
          "mbus2", // bus
          "1122334455"); // content*/
}

void test_aes()
{
    vector<uchar> key;

    hex2bin("0123456789abcdef0123456789abcdef", &key);
    string poe =
        "Once upon a midnight dreary, while I pondered, weak and weary,\n"
        "Over many a quaint and curious volume of forgotten lore\n";

    while (poe.length() % 16 != 0)
    {
        poe += ".";
    }

    uchar iv[16];
    memset(iv, 0xaa, 16);

    uchar in[poe.length()];
    memcpy(in, &poe[0], poe.size());

    debug("(aes) input: \"%s\"\n", poe.c_str());

    uchar out[sizeof(in)];
    AES_CBC_encrypt_buffer(out, in, sizeof(in), safeButUnsafeVectorPtr(key), iv);

    vector<uchar> outv(out, out+sizeof(out));
    string s = bin2hex(outv);
    debug("(aes) encrypted: \"%s\"\n", s.c_str());

    uchar back[sizeof(in)];
    AES_CBC_decrypt_buffer(back, out, sizeof(in), safeButUnsafeVectorPtr(key), iv);

    string b = string(back, back+sizeof(back));
    debug("(aes) decrypted: \"%s\"\n", b.c_str());

    if (poe != b)
    {
        printf("ERROR! aes with IV encrypt decrypt failed!\n");
    }

    AES_ECB_encrypt(in, safeButUnsafeVectorPtr(key), out, sizeof(in));
    AES_ECB_decrypt(out, safeButUnsafeVectorPtr(key), back, sizeof(in));

    if (memcmp(back, in, sizeof(in)))
    {
        printf("ERROR! aes encrypt decrypt (no iv) failed!\n");
    }
}

void test_is_hex(const char *hex, bool expected_ok, bool expected_invalid, bool strict)
{
    bool got_invalid;
    bool got_ok;
    if (strict) got_ok = isHexStringStrict(hex, &got_invalid);
    else got_ok = isHexStringFlex(hex, &got_invalid);

    if (got_ok != expected_ok || got_invalid != expected_invalid)
    {
        printf("ERROR! hex string %s was expected to be %d (invalid %d) but got %d (invalid %d)\n",
               hex,
               expected_ok, expected_invalid, got_ok, got_invalid);
    }
}

void test_hex()
{
    test_is_hex("00112233445566778899aabbccddeeff", true, false, true);
    test_is_hex("00112233445566778899AABBCCDDEEFF", true, false, true);
    test_is_hex("00112233445566778899AABBCCDDEEF", true, true, true);
    test_is_hex("00112233445566778899AABBCCDDEEFG", false, false, true);

    test_is_hex("00 11 22 33#44|55#66 778899aabbccddeeff", true, false, false);
    test_is_hex("00 11 22 33#4|55#66 778899aabbccddeeff", true, true, false);
}

void test_translate()
{
    Translate::Lookup lookup1 =
        Translate::Lookup()
        .add(Translate::Rule("ACCESS_BITS", Translate::MapType::BitToString)
             .set(MaskBits(0xf0))
             .add(Translate::Map(0x10, "NO_ACCESS", TestBit::Set))
             .add(Translate::Map(0x20, "ALL_ACCESS", TestBit::Set))
             .add(Translate::Map(0x40, "TEMP_ACCESS", TestBit::Set))
            )
        .add(Translate::Rule("ACCESSOR_TYPE", Translate::MapType::IndexToString)
             .set(MaskBits(0x0f))
             .add(Translate::Map(0x00, "ACCESSOR_RED", TestBit::Set))
             .add(Translate::Map(0x07, "ACCESSOR_GREEN", TestBit::Set))
            )
        ;

   Translate::Lookup lookup2 =
        {
            {
                {
                    "FLOW_FLAGS",
                    Translate::MapType::BitToString,
                    AlwaysTrigger,
                    MaskBits(0x3f),
                    "OOOK",
                    {
                        { 0x01, "BACKWARD_FLOW" },
                        { 0x02, "DRY" },
                        { 0x10, "TRIG" },
                        { 0x20, "COS" },
                    }
                },
            },
        };

    Translate::Lookup lookup3 =
        {
            {
                {
                    "NO_FLAGS",
                    Translate::MapType::BitToString,
                    AlwaysTrigger,
                    MaskBits(0x03),
                    "OK",
                    {
                        // Test that 0x01 is set, means OK (ie installed)
                        // Not set means not installed.
                        { 0x01, "NOT_INSTALLED", TestBit::NotSet },
                        { 0x02, "FOO" },
                    }
                },
            },
        };

    Translate::Lookup lookup4 =
        Translate::Lookup()
        .add(Translate::Rule("CURRENT_ALARMS_GENERAL", Translate::MapType::BitToString)
             .set(TriggerBits(0x000080))
             .set(MaskBits(0xFAA000))
             .add(Translate::Map(0x008000, "general_alarm"))
             .add(Translate::Map(0x002000, "general_alarm"))
             .add(Translate::Map(0x800000, "general_alarm"))
             .add(Translate::Map(0x400000, "general_alarm"))
             .add(Translate::Map(0x200000, "general_alarm"))
             .add(Translate::Map(0x100000, "general_alarm"))
             .add(Translate::Map(0x080000, "general_alarm"))
             .add(Translate::Map(0x020000, "general_alarm"))
            )
        .add(Translate::Rule("CURRENT_ALARMS", Translate::MapType::BitToString)
             .set(MaskBits(0xFAA000))
             .set(DefaultMessage("no_alarm"))
             .add(Translate::Map(0x008000, "leakage"))
             .add(Translate::Map(0x002000, "meter_blocked"))
             .add(Translate::Map(0x800000, "back_flow"))
             .add(Translate::Map(0x400000, "underflow"))
             .add(Translate::Map(0x200000, "overflow"))
             .add(Translate::Map(0x100000, "submarine"))
             .add(Translate::Map(0x080000, "sensor_fraud"))
             .add(Translate::Map(0x020000, "mechanical_fraud"))
            );

    string s, e;
    uint8_t bits;

    bits = 0xa0;
    s = sortStatusString(lookup1.translate(bits));
    e = sortStatusString("ALL_ACCESS ACCESS_BITS_80 ACCESSOR_RED");
    if (s != e)
    {
        printf("ERROR lookup1 0x%02x expected \"%s\" but got \"%s\"\n", bits, e.c_str(), s.c_str());
    }

    bits = 0x35;
    s = sortStatusString(lookup1.translate(bits));
    e = sortStatusString("NO_ACCESS ALL_ACCESS ACCESSOR_TYPE_5");
    if (s != e)
    {
        printf("ERROR lookup1 0x%02x expected \"%s\" but got \"%s\"\n", bits, e.c_str(), s.c_str());
    }

    bits = 0x02;
    s = lookup2.translate(0x02);
    e = "DRY";
    if (s != e)
    {
        printf("ERROR lookup2 0x%02x expected \"%s\" but got \"%s\"\n", bits, e.c_str(), s.c_str());
    }

    bits = 0x00;
    s = lookup2.translate(bits);
    e = "OOOK";
    if (s != e)
    {
        printf("ERROR lookup2 0x%02x expected \"%s\" but got \"%s\"\n", bits, e.c_str(), s.c_str());
    }

    // Verify that the not set 0x01 bit translates to NOT_INSTALLED
    // The set bit 0x02 translates to FOO.
    bits = 0x02;
    s = sortStatusString(lookup3.translate(0x02));
    e = sortStatusString("NOT_INSTALLED FOO");
    if (s != e)
    {
        printf("ERROR lookup3 0x%02x expected \"%s\" but got \"%s\"\n", bits, e.c_str(), s.c_str());
    }

    bits = 0x01;
    s = lookup3.translate(bits);
    e = "OK";
    if (s != e)
    {
        printf("ERROR lookup3 0x%02x expected \"%s\" but got \"%s\"\n", bits, e.c_str(), s.c_str());
    }

    uint64_t alarm_bits = 0x000080;
    s = lookup4.translate(alarm_bits);
    e = "no_alarm";
    if (s != e)
    {
        printf("ERROR lookup4 0x%06llx expected \"%s\" but got \"%s\"\n",
               (unsigned long long)alarm_bits, e.c_str(), s.c_str());
    }

    alarm_bits = 0x402000;
    s = lookup4.translate(alarm_bits);
    e = "meter_blocked underflow";
    if (s != e)
    {
        printf("ERROR lookup4 0x%06llx expected \"%s\" but got \"%s\"\n",
               (unsigned long long)alarm_bits, e.c_str(), s.c_str());
    }

    alarm_bits = 0x402080;
    s = lookup4.translate(alarm_bits);
    e = "general_alarm meter_blocked underflow";
    if (s != e)
    {
        printf("ERROR lookup4 0x%06llx expected \"%s\" but got \"%s\"\n",
               (unsigned long long)alarm_bits, e.c_str(), s.c_str());
    }

}

void test_translate_unknown_bits()
{
    // BitToString with explicit mask 0xf0, but map entries only cover 0x10/0x20/0x40,
    // so 0x80 is inside the mask yet has no map entry -> it is an "unknown" bit.
    // Also has an IndexToString rule which must never contribute unknowns or names.
    Translate::Lookup lookup =
        Translate::Lookup()
        .add(Translate::Rule("FLAGS", Translate::MapType::BitToString)
             .set(MaskBits(0xf0))
             .add(Translate::Map(0x10, "A", TestBit::Set))
             .add(Translate::Map(0x20, "B", TestBit::Set))
             .add(Translate::Map(0x40, "C", TestBit::Set))
             )
        .add(Translate::Rule("INDEX", Translate::MapType::IndexToString)
             .set(MaskBits(0x0f))
             .add(Translate::Map(0x00, "IDX0", TestBit::Set))
             )
        ;

    // 0x80: in-mask but uncovered -> unknown = 0x80.
    {
        auto u = lookup.unknownBits(0x80);
        if (u.size() != 1) { printf("ERROR unknownBits(0x80): expected 1 rule, got %zu\n", u.size()); }
        auto i = u.find("FLAGS");
        if (i == u.end()) { printf("ERROR unknownBits(0x80): expected FLAGS key\n"); }
        else if (i->second != 0x80) { printf("ERROR unknownBits(0x80): expected 0x80 got 0x%llx\n", (unsigned long long)i->second); }
    }

    // 0xb0: covered bits also set; only 0x80 remains unknown.
    {
        auto u = lookup.unknownBits(0x80 | 0x10 | 0x20);
        auto i = u.find("FLAGS");
        if (i == u.end() || i->second != 0x80) { printf("ERROR unknownBits(0xb0): expected FLAGS=0x80\n"); }
    }

    // 0x30: only covered bits set -> the rule is still reported, with unknown 0.
    {
        auto u = lookup.unknownBits(0x30);
        auto i = u.find("FLAGS");
        if (i == u.end() || i->second != 0) { printf("ERROR unknownBits(0x30): expected FLAGS=0\n"); }
    }

    // flagNames: only BitToString "to" names, IndexToString names excluded.
    {
        auto n = lookup.flagNames();
        string j;
        for (string s : n) j += s + ",";
        if (j != "A,B,C,") { printf("ERROR flagNames: expected \"A,B,C,\" got \"%s\"\n", j.c_str()); }
    }

    // AutoMask rules still report 0: with no explicit mask their span is the OR of
    // their map bits, so every bit they touch is by definition mapped.
    {
        Translate::Lookup am =
            Translate::Lookup()
            .add(Translate::Rule("AUTO", Translate::MapType::BitToString)
                 .add(Translate::Map(0x01, "X", TestBit::Set))
                 .add(Translate::Map(0x02, "Y", TestBit::Set))
                 )
            ;
        auto u = am.unknownBits(0xff);
        auto i = u.find("AUTO");
        if (i == u.end() || i->second != 0) { printf("ERROR auto unknownBits: expected AUTO=0\n"); }
    }

    // A rule whose trigger bits are not present in the input must be skipped.
    {
        Translate::Lookup tr =
            Translate::Lookup()
            .add(Translate::Rule("TRIG", Translate::MapType::BitToString)
                 .set(TriggerBits(0x02))
                 .set(MaskBits(0x38))
                 .add(Translate::Map(0x08, "T1", TestBit::Set))
                 )
            ;
        // 0x20 is unknown for the rule, but the trigger bit 0x02 is not set -> skipped.
        auto u = tr.unknownBits(0x20);
        if (u.find("TRIG") != u.end()) { printf("ERROR trigger not set should be skipped\n"); }
        // With the trigger bit set, 0x20 is reported as unknown.
        auto u2 = tr.unknownBits(0x20 | 0x02);
        auto i = u2.find("TRIG");
        if (i == u2.end() || i->second != 0x20) { printf("ERROR trigger set should report TRIG=0x20\n"); }
    }

}

void test_translate_pre_shift_right()
{
    // Mimics kamwater's duration-bucket encoding (0=none, 1=1-8h, 2=9-24h, 3=2-3 days, ...)
    // which needs to be reused at several different bit offsets within the same status word,
    // instead of duplicating the same map{} table once per offset.
    Translate::Lookup duration =
        Translate::Lookup()
        .add(Translate::Rule("DURATION", Translate::MapType::IndexToString)
             .set(MaskBits(0x0007))
             .set(PreShiftRight(4))
             .add(Translate::Map(0, "none"))
             .add(Translate::Map(1, "1-8 hours"))
             .add(Translate::Map(2, "9-24 hours"))
             .add(Translate::Map(3, "2-3 days"))
            );

    // Index 2 ("9-24 hours") lives at bits 4-6, ie 0b010 << 4 = 0x20.
    string s = duration.translate(0x0020);
    string e = "9-24 hours";
    if (s != e)
    {
        printf("ERROR translate_pre_shift_right 0x%x expected \"%s\" but got \"%s\"\n", 0x0020, e.c_str(), s.c_str());
    }

    // Without the shift, the very same raw bits are misread as index 0 ("none"),
    // proving the shift is actually applied before matching, not ignored.
    Translate::Lookup no_shift =
        Translate::Lookup()
        .add(Translate::Rule("DURATION", Translate::MapType::IndexToString)
             .set(MaskBits(0x0007))
             .add(Translate::Map(0, "none"))
             .add(Translate::Map(1, "1-8 hours"))
             .add(Translate::Map(2, "9-24 hours"))
             .add(Translate::Map(3, "2-3 days"))
            );
    s = no_shift.translate(0x0020);
    e = "none";
    if (s != e)
    {
        printf("ERROR translate_pre_shift_right (no shift) 0x%x expected \"%s\" but got \"%s\"\n", 0x0020, e.c_str(), s.c_str());
    }

    // The shift also applies to translateToObject (used when adding structured)
    Translate::Lookup flags =
        Translate::Lookup()
        .add(Translate::Rule("FLAGS", Translate::MapType::BitToString)
             .set(MaskBits(0x0003))
             .set(PreShiftRight(8))
             .add(Translate::Map(0x01, "DRY"))
             .add(Translate::Map(0x02, "LEAK"))
            );

    // DRY (bit 0 after shift) and LEAK (bit 1 after shift) live at bits 8 and 9 of the raw value.
    map<string,bool> obj = flags.translateToObject(0x0100);
    if (obj["DRY"] != true || obj["LEAK"] != false)
    {
        printf("ERROR translate_pre_shift_right object 0x100 expected DRY=true LEAK=false but got DRY=%d LEAK=%d\n",
               obj["DRY"], obj["LEAK"]);
    }
}

void test_slip()
{
    vector<uchar> from = { 1, 0xc0, 3, 4, 5, 0xdb };
    vector<uchar> expected_to = { 0xc0, 1, 0xdb, 0xdc, 3, 4, 5, 0xdb, 0xdd, 0xc0 };
    vector<uchar> to;
    vector<uchar> back;

    addSlipFraming(from, to);

    if (expected_to != to)
    {
        printf("ERROR slip 1\n");
    }

    size_t frame_length = 0;
    removeSlipFraming(to, &frame_length, back);

    if (back != from)
    {
        printf("ERROR slip 2\n");
    }

    if (to.size() != frame_length)
    {
        printf("ERROR slip 3\n");
    }

    vector<uchar> more = { 0xc0, 0xc0, 0xc0, 1, 2, 3, 4, 5, 6, 7, 8 };
    addSlipFraming(more, to);

    frame_length = 0;
    removeSlipFraming(to, &frame_length, back);

    if (back != from)
    {
        printf("ERROR slip 4\n");
    }

    to.erase(to.begin(), to.begin()+frame_length);
    removeSlipFraming(to, &frame_length, back);

    if (back != more)
    {
        printf("ERROR slip 5\n");
    }

    vector<uchar> again = { 0xc0 };
    removeSlipFraming(again, &frame_length, back);

    if (frame_length != 0)
    {
        printf("ERROR slip 6\n");
    }

    vector<uchar> againn = { 0xc0, 1, 2, 3, 4, 5 };
    removeSlipFraming(againn, &frame_length, back);

    if (frame_length != 0)
    {
        printf("ERROR slip 7\n");
    }

}

void test_iu891a_slip()
{
    // Build a valid non-IND frame: endpoint, msg_id, status, payload, crc16.
    auto make_frame = [](vector<uchar> &msg)
    {
        // `msg` holds all data bytes except the trailing 2-byte CRC.
        uint16_t crc = ~crc16_CCITT(&msg[0], msg.size());
        msg.push_back(crc & 0xff);
        msg.push_back((crc >> 8) & 0xff);
    };

    // 1. Empty buffer (receive() delivered zero bytes): must be PartialFrame, NOT
    //    ErrorInFrame, and leave frame_length_out at zero so callers branch safely.
    {
        vector<uchar> data;
        FrameStatus status;
        size_t len = 0xff;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(data, out, &len, &ep, &mid, &st, &rssi);
        if (status != PartialFrame)
            printf("ERROR iu891a_slip 1: empty buffer should be PartialFrame, got %s\n", toString(status));
        if (len != 0)
            printf("ERROR iu891a_slip 1: empty buffer should set frame_length=0, got %zu\n", len);
        if (!out.empty())
            printf("ERROR iu891a_slip 1: empty buffer should produce no payload\n");
    }

    // 2. Only SLIP END markers (C0): holding leading C0s before the payload arrives
    //    (byte-at-a-time feeding) must stay PartialFrame, not ErrorInFrame.
    {
        vector<uchar> data = { 0xc0, 0xc0, 0xc0 };
        FrameStatus status;
        size_t len = 0;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(data, out, &len, &ep, &mid, &st, &rssi);
        if (status != PartialFrame)
            printf("ERROR iu891a_slip 2: all-C0 buffer should be PartialFrame, got %s\n", toString(status));
    }

    // 3. A well-formed complete frame must decode to FullFrame with header + payload.
    {
        vector<uchar> msg = { 0x01, 0x04, 0x00, 0xde, 0xad, 0xbe, 0xef };
        make_frame(msg);

        vector<uchar> raw;
        addSlipFraming(msg, raw);

        FrameStatus status;
        size_t len = 0;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(raw, out, &len, &ep, &mid, &st, &rssi);

        if (status != FullFrame)
        {
            printf("ERROR iu891a_slip 3: complete frame should be FullFrame, got %s\n", toString(status));
            return;
        }
        if (ep != 0x01 || mid != 0x04 || st != 0x00)
            printf("ERROR iu891a_slip 3: bad header ep=%d mid=%d st=%d\n", ep, mid, st);
        vector<uchar> expected = { 0xde, 0xad, 0xbe, 0xef };
        if (out != expected)
            printf("ERROR iu891a_slip 3: bad payload (got %zu bytes)\n", out.size());
    }

    // 4. A SLIP-completed frame that deslips to fewer than 5 bytes is genuinely
    //    too short -> ErrorInFrame (this is the pre-existing <5 behaviour).
    {
        vector<uchar> msg = { 0x01, 0x02 };   // 2 bytes + 2 crc = 4 < 5
        make_frame(msg);

        vector<uchar> raw;
        addSlipFraming(msg, raw);

        FrameStatus status;
        size_t len = 0;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(raw, out, &len, &ep, &mid, &st, &rssi);
        if (status != ErrorInFrame)
            printf("ERROR iu891a_slip 4: too-short frame should be ErrorInFrame, got %s\n", toString(status));
    }

    // 5. Byte-at-a-time: a frame accumulated one receive() byte at a time must read
    //    as PartialFrame for every incomplete prefix, then FullFrame when complete.
    {
        vector<uchar> msg = { 0x09, 0x20, 0xde, 0xad };
        make_frame(msg);
        vector<uchar> raw;
        addSlipFraming(msg, raw);

        vector<uchar> buf;
        for (size_t i = 0; i < raw.size(); i++)
        {
            buf.push_back(raw[i]);
            FrameStatus status;
            size_t len = 0;
            vector<uchar> out;
            int ep = 0, mid = 0, st = 0, rssi = 0;
            status = iu891a_check_frame(buf, out, &len, &ep, &mid, &st, &rssi);
            if (i < raw.size()-1 && status == FullFrame)
                printf("ERROR iu891a_slip 5: incomplete prefix (%zu/%zu) must not be FullFrame\n", i+1, raw.size());
        }

        FrameStatus status;
        size_t len = 0;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(buf, out, &len, &ep, &mid, &st, &rssi);
        if (status != FullFrame)
            printf("ERROR iu891a_slip 5: complete frame should be FullFrame, got %s\n", toString(status));
    }

    // 6. Collapse of an over-long leading run of 0xc0.
    auto run_of = [](size_t n)
    {
        vector<uchar> v;
        v.reserve(n + 1);
        v.resize(n, 0xc0);
        return v;
    };

    // 150 leading 0xc0 -> collapsed to a single one.
    {
        vector<uchar> buf = run_of(150);
        iu891a_collapse_excess_end(buf, 100);
        if (buf.size() != 1 || buf[0] != 0xc0)
            printf("ERROR iu891a_slip 6: 150 c0 should collapse to 1, got %zu\n", buf.size());
    }

    // Exactly at the limit (100) -> left untouched.
    {
        vector<uchar> buf = run_of(100);
        iu891a_collapse_excess_end(buf, 100);
        if (buf.size() != 100)
            printf("ERROR iu891a_slip 6: 100 c0 (== limit) should be kept, got %zu\n", buf.size());
    }

    // Just over the limit (101) -> collapsed to a single one.
    {
        vector<uchar> buf = run_of(101);
        iu891a_collapse_excess_end(buf, 100);
        if (buf.size() != 1 || buf[0] != 0xc0)
            printf("ERROR iu891a_slip 6: 101 c0 should collapse to 1, got %zu\n", buf.size());
    }

    // Leading 0xc0-run + a partially-received payload: only the run collapses, the
    // payload bytes are preserved.
    {
        vector<uchar> buf = run_of(250);
        buf.push_back(0x09);   // first payload byte arrives after a C0 flood
        buf.push_back(0x20);
        iu891a_collapse_excess_end(buf, 100);
        if (buf.size() != 3 || buf[0] != 0xc0 || buf[1] != 0x09 || buf[2] != 0x20)
            printf("ERROR iu891a_slip 6: c0-run + payload should become {c0,09,20}, got %zu bytes\n", buf.size());
    }

    // No leading 0xc0 -> untouched regardless of size.
    {
        vector<uchar> buf = { 0x09, 0x20, 0xde };
        iu891a_collapse_excess_end(buf, 100);
        if (buf.size() != 3)
            printf("ERROR iu891a_slip 6: buffer without leading c0 must be untouched, got %zu\n", buf.size());
    }

    // End-to-end: a valid SLIP frame hidden behind a 150-byte C0 flood still decodes.
    {
        vector<uchar> msg = { 0x07, 0x11, 0x02, 0xaa, 0x55 };
        make_frame(msg);

        vector<uchar> escaped;
        addSlipFraming(msg, escaped);

        vector<uchar> raw = run_of(150);   // flood of idle C0s before the real frame
        raw.insert(raw.end(), escaped.begin(), escaped.end());

        iu891a_collapse_excess_end(raw, 100);

        FrameStatus status;
        size_t len = 0;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(raw, out, &len, &ep, &mid, &st, &rssi);
        if (status != FullFrame)
            printf("ERROR iu891a_slip 6: frame behind c0 flood should still be FullFrame, got %s\n", toString(status));
    }

    // 7. A bogus short frame (a single 0x55 byte) in front of a real frame must NOT
    //    drop the real frame. The classifier must report a usable consumed-offset
    //    (frame_length > 0) for the bad frame, and advancing past it (as
    //    processSerialData now does) must leave the real frame to decode to FullFrame.
    {
        vector<uchar> buf;
        buf.push_back(0xc0); buf.push_back(0x55); buf.push_back(0xc0);   // bogus 1-byte frame

        vector<uchar> real = { 0x03, 0x20, 0x00, 0xab, 0xcd };
        make_frame(real);
        vector<uchar> escaped;
        addSlipFraming(real, escaped);
        buf.insert(buf.end(), escaped.begin(), escaped.end());           // real frame right behind

        size_t original_size = buf.size();
        FrameStatus status;
        size_t len = 0;
        vector<uchar> out;
        int ep = 0, mid = 0, st = 0, rssi = 0;
        status = iu891a_check_frame(buf, out, &len, &ep, &mid, &st, &rssi);

        if (status != ErrorInFrame)
            printf("ERROR iu891a_slip 7: first (bogus) frame should be ErrorInFrame, got %s\n", toString(status));
        if (len == 0 || len >= original_size)
            printf("ERROR iu891a_slip 7: bad frame must report usable offset < buffer, got %zu / %zu\n", len, original_size);

        // Guard so the erase below is always valid even on the above (failed) check.
        if (len == 0 || len >= original_size) return;

        // Advance past the bogus frame, exactly as processSerialData does.
        buf.erase(buf.begin(), buf.begin()+len);

        status = iu891a_check_frame(buf, out, &len, &ep, &mid, &st, &rssi);
        if (status != FullFrame)
            printf("ERROR iu891a_slip 7: real frame should still be FullFrame after skipping bogus one, got %s\n", toString(status));
        vector<uchar> expected = { 0xab, 0xcd };
        if (out != expected)
            printf("ERROR iu891a_slip 7: bad real-frame payload after skip (got %zu bytes)\n", out.size());
    }
}

void test_metise()
{
    // The checksum test vectors from appendix A.2 of the Metis-e manual.
    vector<uchar> v;
    hex2bin("0201000002870100160204040041424344", &v);
    if (metiseChecksum(v, 0, 4) != 0x03) printf("ERROR metise 1: checksum vector 1\n");
    if (metiseChecksum(v, 4, 5) != 0x92) printf("ERROR metise 1: checksum vector 2\n");
    if (metiseChecksum(v, 9, 8) != 0x06) printf("ERROR metise 1: checksum vector 3\n");

    // Requests from the examples in the manual.
    struct { uchar cmd; const char *options; const char *expected; } reqs[] = {
        { METISE_CMD_DATARX_START_REQ, "", "0202000000" },
        { METISE_CMD_DATARX_STOP_REQ, "", "0203000001" },
        { METISE_CMD_GET_REQ, "090181", "02050300090181" "8D" },
        { METISE_CMD_GET_REQ, "090180", "02050300090180" "8C" },
        { METISE_CMD_SETRAM_REQ, "0B010A", "021203000B010A" "13" },
        { METISE_CMD_SET_REQ, "070101", "02040300070101" "02" },
    };
    for (auto &r : reqs)
    {
        vector<uchar> options, request;
        hex2bin(r.options, &options);
        buildMetisERequest(r.cmd, options, request);
        string got = bin2hex(request);
        if (got != r.expected) printf("ERROR metise 2: expected %s got %s\n", r.expected, got.c_str());
    }

    // The CMD_DATAEX_IND example of the manual, rssi -45, a timestamp, T mode, frame format A,
    // preceded by garbage and followed by the start of the next frame.
    string ind = "02812A000D01D30E04FA9CAE06030102050101"
        "0619" "4793444433221155378C20758B8877665593445508FF040000" "F1";
    vector<uchar> data;
    hex2bin("FF0002AA" + ind + "0281", &data);

    size_t skipped = 0, frame_length = 0;
    int cmd = 0;
    vector<uchar> payload;
    FrameStatus status = checkMetisEFrame(data, &skipped, &frame_length, &cmd, payload);
    if (status != FullFrame || skipped != 4 || frame_length != ind.length()/2 || cmd != METISE_CMD_DATAEX_IND)
    {
        printf("ERROR metise 3: got %s skipped=%zu frame_length=%zu cmd=%02x\n",
               toString(status), skipped, frame_length, cmd);
    }

    vector<uchar> frame;
    int rssi = 0;
    LinkMode lm = LinkMode::UNKNOWN;
    bool ok = decodeMetisEDataInd(payload, frame, &rssi, &lm);
    string got = bin2hex(frame);
    if (!ok || rssi != -45 || lm != LinkMode::T1 ||
        got != "194793444433221155378C20758B8877665593445508FF040000")
    {
        printf("ERROR metise 4: ok=%d rssi=%d lm=%s frame=%s\n", ok, rssi, toString(lm), got.c_str());
    }

    // What remains is the start of a frame.
    data.erase(data.begin(), data.begin()+skipped+frame_length);
    status = checkMetisEFrame(data, &skipped, &frame_length, &cmd, payload);
    if (status != PartialFrame || skipped != 0) printf("ERROR metise 5: expected partial frame\n");

    // A bad checksum is skipped.
    data.clear();
    hex2bin("02440300010100" "00", &data);
    status = checkMetisEFrame(data, &skipped, &frame_length, &cmd, payload);
    if (status != PartialFrame || skipped != data.size()) printf("ERROR metise 6: bad checksum not skipped\n");

    // The factory settings confirmation of the manual (10.2.7.1), where the checksum is
    // printed as C5 (copied from the firmware version example) but the bytes give CE.
    data.clear();
    hex2bin("02450D000101008008332211" "0C02020000" "CE", &data);
    status = checkMetisEFrame(data, &skipped, &frame_length, &cmd, payload);
    vector<uchar> fs;
    if (status != FullFrame || cmd != (METISE_CMD_GET_REQ|METISE_CNF) ||
        !findMetisEOption(payload, METISE_OPT_FACTORYSETTINGS, &fs) || fs.size() != 8 || fs[3] != METISE_PRODUCT_ID)
    {
        printf("ERROR metise 7: factory settings not found\n");
    }

    // Receive modes.
    if (metisERxMode(parseLinkModes("t1")) != METISE_RXMODE_T) printf("ERROR metise 8: t1\n");
    if (metisERxMode(parseLinkModes("c1")) != METISE_RXMODE_C) printf("ERROR metise 8: c1\n");
    if (metisERxMode(parseLinkModes("c1,t1")) != METISE_RXMODE_CT) printf("ERROR metise 8: c1,t1\n");
    if (metisERxMode(parseLinkModes("s1")) != METISE_RXMODE_S) printf("ERROR metise 8: s1\n");
    if (metisERxMode(parseLinkModes("s1,t1")) != -1) printf("ERROR metise 8: s1,t1\n");
}

void test_dvs()
{
    DifVifKey dvk("0B2B");

    if (dvk.dif() != 0x0b || dvk.vif() != 0x2b || dvk.hasDifes() || dvk.hasVifes())
    {
        printf("ERROR test_dvs 1\n");
    }

    string third = vifeType(0, 0xef, 0x01);
    if (third != "Reserved for future third extension table")
    {
        printf("ERROR test_dvs 2 expected \"Reserved for future third extension table\" got \"%s\"\n", third.c_str());
    }

    // High continuation bit should not affect the textual VIFE code.
    string third_cont = vifeType(0, 0xef, 0x81);
    if (third_cont != "Reserved for future third extension table")
    {
        printf("ERROR test_dvs 3 expected \"Reserved for future third extension table\" got \"%s\"\n", third_cont.c_str());
    }

    string mfct = vifeType(0, 0xff, 0x22);
    if (mfct != "Manufacturer specific")
    {
        printf("ERROR test_dvs 4 expected \"Manufacturer specific\" got \"%s\"\n", mfct.c_str());
    }
}

void test_ascii_detection()
{
    string s = "000008";
    if (isLikelyAscii(s))
    {
        printf("ERROR >%s< should not be likely ascii\n", s.c_str());
    }
    s = "41424344";
    if (!isLikelyAscii(s))
    {
        printf("ERROR >%s< should be likely ascii\n", s.c_str());
    }
    s = "000041424344";
    if (!isLikelyAscii(s))
    {
        printf("ERROR >%s< should be likely ascii\n", s.c_str());
    }
    s = "000041194300";
    if (isLikelyAscii(s))
    {
        printf("ERROR >%s< should not be likely ascii\n", s.c_str());
    }
}

void test_join(string a, string b, string s)
{
    string t = joinStatusOKStrings(a, b);
    if (t != s)
    {
        printf("Expected joinStatusString(\"%s\",\"%s\") to be \"%s\" but got \"%s\"\n",
               a.c_str(), b.c_str(), s.c_str(), t.c_str());
    }

}

void test_status_join()
{
    test_join("OK", "OK", "OK");
    test_join("", "", "OK");
    test_join("OK", "", "OK");
    test_join("", "OK", "OK");
    test_join("null", "OK", "OK");
    test_join("null", "null", "OK");
    test_join("ERROR FLOW", "OK", "ERROR FLOW");
    test_join("ERROR FLOW", "", "ERROR FLOW");
    test_join("OK", "ERROR FLOW", "ERROR FLOW");
    test_join("", "ERROR FLOW", "ERROR FLOW");
    test_join("ERROR", "FLOW", "ERROR FLOW");
    test_join("ERROR", "null", "ERROR");
    test_join("A B C", "D E F G", "A B C D E F G");
}

void test_sort(string in, string out)
{
    string t = sortStatusString(in);
    if (t != out)
    {
        printf("Expected sortStatusString(\"%s\") to be \"%s\" but got \"%s\"\n",
               in.c_str(), out.c_str(), t.c_str());
    }
}

void test_status_sort()
{
    test_sort("C B A", "A B C");
    test_sort("ERROR BUSY FLOW ERROR", "BUSY ERROR FLOW");
    test_sort("X X X Y Y Z A B C A A AAAA AA AAA", "A AA AAA AAAA B C X Y Z");
}

void test_field_matcher()
{
    // 04 dif (32 Bit Integer/Binary Instantaneous value)
    // 13 vif (Volume l)
    // 2F4E0000 ("total_m3":20.015)

    FieldMatcher m1 = FieldMatcher::build()
        .set(MeasurementType::Instantaneous)
        .set(VIFRange::Volume);

    string v1 = "2F4E0000";
    DVEntry e1(0,
               DifVifKey("0413"),
               MeasurementType::Instantaneous,
               Vif(0x13),
               { },
               { },
               StorageNr(0),
               TariffNr(0),
               SubUnitNr(0),
               v1);

    if (!m1.matches(e1))
    {
        printf("ERROR expected match for field matcher test 1 !\n");
    }

    // 81 dif (8 Bit Integer/Binary Instantaneous value)
    // 01 dife (subunit=0 tariff=0 storagenr=2)
    // 10 vif (Volume)
    // FC combinable vif (Extension)
    // 0C combinable vif (DeltaBetween...)
    // 03 ("external_temperature_c":3)

    FieldMatcher m2 = FieldMatcher::build()
        .set(MeasurementType::Instantaneous)
        .set(StorageNr(2))
        .set(VIFRange::Volume)
        .add(VIFCombinable::Any);

    string v2 = "03";
    DVEntry e2(0,
               DifVifKey("810110FC0C"),
               MeasurementType::Instantaneous,
               Vif(0x10),
               { VIFCombinable::DeltaBetweenImportAndExport },
               { },
               StorageNr(2),
               TariffNr(0),
               SubUnitNr(0),
               v2);

    if (!m2.matches(e2))
    {
        printf("ERROR expected match for field matcher test 2 !\n");
    }

    FieldMatcher m3 = FieldMatcher::build()
        .set(MeasurementType::Instantaneous)
        .set(StorageNr(2))
        .set(VIFRange::Volume)
        .add(VIFCombinable::DeltaBetweenImportAndExport);

    if (!m3.matches(e2))
    {
        printf("ERROR expected match for field matcher test 3 !\n");
    }

    FieldMatcher m4 = FieldMatcher::build()
        .set(MeasurementType::Instantaneous)
        .set(StorageNr(2))
        .set(VIFRange::Volume)
        .add(VIFCombinable::ValueDuringUpperLimitExceeded);

    if (m4.matches(e2))
    {
        printf("ERROR expected NO match for field matcher test 4 !\n");
    }

}

void test_unit(string in, bool expected_ok, string expected_vname, Unit expected_unit)
{
    Unit unit;
    string vname;

    bool ok = extractUnit(in, &vname, &unit);

    if (ok != expected_ok ||
        vname != expected_vname ||
        unit != expected_unit)
    {
        printf("ERROR expected ok=%d vname=%s unit=%s but got\n"
               "      but got  ok=%d vname=%s unit=%s\n",
               expected_ok, expected_vname.c_str(), unitToStringUpperCase(expected_unit).c_str(),
               ok, vname.c_str(), unitToStringUpperCase(unit).c_str());
    }
}

void test_units_extraction()
{
    test_unit("total_kwh", true, "total", Unit::KWH);
    test_unit("total_", false, "", Unit::Unknown);
    test_unit("total", false, "", Unit::Unknown);
    test_unit("", false, "", Unit::Unknown);
    test_unit("_c", false, "", Unit::Unknown);

    test_unit("work__c", true, "work_", Unit::C);

    test_unit("water_c", true, "water", Unit::C);
    test_unit("walk_counter", true, "walk", Unit::COUNTER);
    test_unit("work_kvarh", true, "work", Unit::KVARH);

    test_unit("now_mjh", true, "now", Unit::MJH);

    test_unit("current_power_consumption_phase1_kw", true, "current_power_consumption_phase1", Unit::KW);
}

void test_expected_failed_si_convert(Unit from_unit,
                                     Unit to_unit,
                                     Quantity q)
{
    SIUnit from_si_unit(from_unit);
    SIUnit to_si_unit(to_unit);
    string fu = unitToStringLowerCase(from_si_unit.asUnit());
    string tu = unitToStringLowerCase(to_si_unit.asUnit());

    if (q != from_si_unit.quantity() || q != to_si_unit.quantity())
    {
        printf("ERROR! Not the expected quantities!\n");
    }
    if (from_si_unit.convertTo(0, to_si_unit, NULL))
    {
        printf("ERROR! Should not be able to convert from %s to %s !\n", fu.c_str(), tu.c_str());
    }
}

void test_si_convert(double from_value, double expected_value,
                     Unit from_unit,
                     string expected_from_unit,
                     Unit to_unit,
                     string expected_to_unit,
                     Quantity q,
                     set<Unit> *from_set,
                     set<Unit> *to_set)
{
    debug("test_si_convert from %.17g %s to %.17g %s\n",
          from_value, expected_from_unit.c_str(),
          expected_value, expected_to_unit.c_str());

    string evs = tostrprintf("%.15g", expected_value);

    SIUnit from_si_unit(from_unit);
    SIUnit to_si_unit(to_unit);
    string fu = unitToStringLowerCase(from_si_unit.asUnit(q));
    string tu = unitToStringLowerCase(to_si_unit.asUnit(q));

    from_set->erase(from_unit);
    to_set->erase(to_unit);

    double e {};
    from_si_unit.convertTo(from_value, to_si_unit, &e);
    string es = tostrprintf("%.15g", e);

    if (canConvert(from_unit, to_unit))
    {
        // Test if conversion was the same using 16 significant digits.
        // I.e. slightly less than the maximum 17 significant digits.
        // Takes up the slack between the old style conversion and the new style conversion
        // which can introduce minor changes in the final digit.
        double ee = convert(from_value, from_unit, to_unit);
        string ees = tostrprintf("%.15g", ee);
        if (es != ees)
        {
            printf("ERROR! SI unit conversion %.15g (%s) from %.15g differs from unit conversion %.15g (%s)! \n",
                   e, es.c_str(), from_value, ee, ees.c_str());
        }
    }
    if (fu != expected_from_unit)
    {
        printf("ERROR! Expected from unit %s (but got %s) when converting si unit %s\n",
               expected_from_unit.c_str(), fu.c_str(), from_si_unit.str().c_str());
    }
    if (tu != expected_to_unit)
    {
        printf("ERROR! Expected to unit %s (but got %s) when converting si unit %s\n",
               expected_to_unit.c_str(), tu.c_str(), to_si_unit.str().c_str());
    }
    if (es != evs)
    {
        printf("ERROR! Expected %.17g [%s] (but got %.17g [%s]) when converting %.17g from %s (%s) to %s (%s)\n",
               expected_value, evs.c_str(), e, es.c_str(), from_value,
               from_si_unit.str().c_str(),
               fu.c_str(),
               to_si_unit.str().c_str(),
               tu.c_str());
    }
}

void test_si_units_siexp()
{
    // m3/s
    SIExp e = SIExp::build().s(-1).m(3);
    if (e.str() != "m³s⁻¹") { printf("ERROR Expected m³s⁻¹ but got \"%s\"\n", e.str().c_str()); }

    SIExp f = SIExp::build().s(1);
    if (f.str() != "s") { printf("ERROR Expected s but got \"%s\"\n", f.str().c_str()); }

    SIExp g = e.mul(f);
    if (g.str() != "m³") { printf("ERROR Expected m³ but got \"%s\"\n", g.str().c_str()); }

    SIExp h = SIExp::build().s(127);

    // Test overflow of exponent for seconds!
    SIExp i = h.mul(f);
    if (i.str() != "!s⁻¹²⁸-Invalid!") { printf("ERROR Expected !s⁻¹²⁸-Invalid! but got \"%s\"\n", i.str().c_str()); }

    SIExp j = e.div(e);
    if (j.str() != "") { printf("ERROR Expected \"\" but got \"%s\"\n", j.str().c_str()); }

    SIExp bad = SIExp::build().k(1).c(1);
    if (bad.str() != "!kc-Invalid!") { printf("ERROR Expected !kc-Invalid! but got \"%s\"\n", bad.str().c_str()); }

}

void test_si_units_basic()
{
    // A kilowatt unit generated from scratch:
    SIUnit kwh(Quantity::Energy, 3.6E6, SIExp().kg(1).m(2).s(-2));

    string expected = "3.6×10⁶kgm²s⁻²";
    if (kwh.str() != expected) printf("ERROR expected kwh to be %s but got %s\n", expected.c_str(), kwh.str().c_str());

    // A kilowatt unit from the unit lookup table.
    SIUnit kwh2(Unit::KWH);

    if (kwh2.str() != expected) printf("ERROR expected second kwh to be %s but got %s\n", expected.c_str(), kwh2.str().c_str());

    // A Celsius unit generated from scratch:
    SIUnit celsius(Quantity::Temperature, 1, SIExp().c(1));

    expected = "1c";
    if (celsius.str() != expected) printf("ERROR expected celsius to be %s but got %s\n", expected.c_str(), celsius.str().c_str());

    // A celsius unit from the Unit.
    SIUnit celsius2(Unit::C);

    if (celsius2.str() != expected) printf("ERROR expected second celsius to be %s but got %s\n", expected.c_str(), celsius2.str().c_str());
}

void fill_with_units_from(Quantity q, set<Unit> *s)
{
    s->clear();
#define X(cname,lcname,hrname,quantity,explanation) if (q == Quantity::quantity) s->insert(Unit::cname);
LIST_OF_UNITS
#undef X
}

void check_units_tested(set<Unit> &from_set, set<Unit> &to_set, Quantity q)
{
    if (from_set.size() > 0)
    {
        printf("ERROR not all units as source in quantity %s tested! Remaining: ", toString(q));
        for (Unit u : from_set) printf("%s ", unitToStringLowerCase(u).c_str());
        printf("\n");
    }
    if (to_set.size() > 0)
    {
        printf("ERROR not all units as targets in quantity %s tested! Remaining: ", toString(q));
        for (Unit u : to_set) printf("%s ", unitToStringLowerCase(u).c_str());
        printf("\n");
    }
}

void check_quantities_tested(set<Quantity> &s)
{
    if (s.size() > 0)
    {
        printf("ERROR not all quantities tested! Remaining: ");
        for (Quantity q : s) printf("%s ", toString(q));
        printf("\n");
    }
}

void test_si_units_conversion()
{
    set<Quantity> q_set;
    set<Unit> from_set;
    set<Unit> to_set;

#define X(quantity,default_unit) q_set.insert(Quantity::quantity);
LIST_OF_QUANTITIES
#undef X

    // Test time units: s, min, h, d, y
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Time);
    fill_with_units_from(Quantity::Time, &from_set);
    fill_with_units_from(Quantity::Time, &to_set);

    // 60 seconds is one minute.
    test_si_convert(60.0, 1.0, Unit::Second, "s", Unit::Minute, "min", Quantity::Time, &from_set, &to_set);
    // 3600 seconds is one hour.
    test_si_convert(3600.0, 1.0, Unit::Second, "s", Unit::Hour, "h", Quantity::Time, &from_set, &to_set);
    // 3600 seconds is 1/24 of a day which is 0.041666666666666664.
    test_si_convert(3600.0, 0.041666666666666664, Unit::Second, "s", Unit::Day, "d", Quantity::Time, &from_set, &to_set);
    // Same test again.
    test_si_convert(3600.0, 1.0/24.0, Unit::Second, "s", Unit::Day, "d", Quantity::Time, &from_set, &to_set);
    // 1 min is 60 seconds.
    test_si_convert(1.0, 60.0, Unit::Minute, "min", Unit::Second, "s", Quantity::Time, &from_set, &to_set);
    // 1 day is 24 hours
    test_si_convert(1.0, 24, Unit::Day, "d", Unit::Hour, "h", Quantity::Time, &from_set, &to_set);
    // 1 month is 1 month.
    test_si_convert(1.0, 1.0, Unit::Month, "month", Unit::Month, "month", Quantity::Time, &from_set, &to_set);
    test_si_convert(1.0, 1.0, Unit::Year, "y", Unit::Year, "y", Quantity::Time, &from_set, &to_set);
    // 100 hours is 100/24 days.
    test_si_convert(100.0, 100.0/24.0, Unit::Hour, "h", Unit::Day, "d", Quantity::Time, &from_set, &to_set);
    // 1 year is 365.2425 days.
    //test_si_convert(1.0, 365.2425, Unit::Year, "y", Unit::Day, "d", Quantity::Time, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Time);

    // Test length units: m
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Length);
    fill_with_units_from(Quantity::Length, &from_set);
    fill_with_units_from(Quantity::Length, &to_set);

    test_si_convert(111.1, 111.1, Unit::M, "m", Unit::M, "m", Quantity::Length, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Length);

    // Test mass units: kg
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Mass);
    fill_with_units_from(Quantity::Mass, &from_set);
    fill_with_units_from(Quantity::Mass, &to_set);

    test_si_convert(222.1, 222.1, Unit::KG, "kg", Unit::KG, "kg", Quantity::Mass, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Mass);

    // Test electrical current units: a
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Amperage);
    fill_with_units_from(Quantity::Amperage, &from_set);
    fill_with_units_from(Quantity::Amperage, &to_set);

    test_si_convert(999.9, 999.9, Unit::Ampere, "a", Unit::Ampere, "a", Quantity::Amperage, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Amperage);

    // Test temperature units: c k f
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Temperature);
    fill_with_units_from(Quantity::Temperature, &from_set);
    fill_with_units_from(Quantity::Temperature, &to_set);

    test_si_convert(0, 273.15, Unit::C, "c", Unit::K, "k", Quantity::Temperature, &from_set, &to_set);
    test_si_convert(10.85, 284.0, Unit::C, "c", Unit::K, "k", Quantity::Temperature, &from_set, &to_set);
    test_si_convert(100.0, -173.15, Unit::K, "k", Unit::C, "c", Quantity::Temperature, &from_set, &to_set);
    test_si_convert(100.0, -279.67, Unit::K, "k", Unit::F, "f", Quantity::Temperature, &from_set, &to_set);
    test_si_convert(100.0, 37.77777777777777, Unit::F, "f", Unit::C, "c", Quantity::Temperature, &from_set, &to_set);
    test_si_convert(0.0, -17.7777777777778, Unit::F, "f", Unit::C, "c", Quantity::Temperature, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Temperature);


    // Test energy units: kwh, mj, gj
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Energy);
    fill_with_units_from(Quantity::Energy, &from_set);
    fill_with_units_from(Quantity::Energy, &to_set);

    // 1 kwh is 1000 wh
    test_si_convert(1.0, 1000, Unit::KWH, "kwh", Unit::WH, "wh", Quantity::Energy, &from_set, &to_set);
    // 2000 wh is 2 wh
    test_si_convert(2000.0, 2.0, Unit::WH, "wh", Unit::KWH, "kwh", Quantity::Energy, &from_set, &to_set);
    // 1 kwh is 3.6 mj
    test_si_convert(1.0, 3.6, Unit::KWH, "kwh", Unit::MJ, "mj", Quantity::Energy, &from_set, &to_set);
    // 1 kwh is 0.0036 gj
    test_si_convert(1.0, 0.0036, Unit::KWH, "kwh", Unit::GJ, "gj", Quantity::Energy, &from_set, &to_set);
    // 1 gj is 1000 mj
    test_si_convert(1.0, 1000.0, Unit::GJ, "gj", Unit::MJ, "mj", Quantity::Energy, &from_set, &to_set);
    // 10 mj is 2.77777 kwh
    test_si_convert(10, 2.7777777777777777, Unit::MJ, "mj", Unit::KWH, "kwh", Quantity::Energy, &from_set, &to_set);
    // 1 ws = 1/3600000 kwh is 1 j = 0.000001 MJ
    test_si_convert(1.0/3600000.0, 0.000001, Unit::KWH, "kwh", Unit::MJ, "mj", Quantity::Energy, &from_set, &to_set);
    // 1 gcal is 1163 kwh
    test_si_convert(1.0, 1163, Unit::GCAL, "gcal", Unit::KWH, "kwh", Quantity::Energy, &from_set, &to_set);
    // 1kwh is 1/1163 gcal
    test_si_convert(1.0, 1.0/1163, Unit::KWH, "kwh", Unit::GCAL, "gcal", Quantity::Energy, &from_set, &to_set);

    // 99 m3c = 99 m3c this is the only test we can do with the m3c energy unit,
    // which cannot be converted into other energy units since we lack the density of the water etc.
    test_si_convert(99.0, 99.0, Unit::M3C, "m3c", Unit::M3C, "m3c", Quantity::Energy, &from_set, &to_set);

    test_expected_failed_si_convert(Unit::M3C, Unit::KWH, Quantity::Energy);

    check_units_tested(from_set, to_set, Quantity::Energy);

    // Test reactive energy kvarh unit: kvarh
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Reactive_Energy);
    fill_with_units_from(Quantity::Reactive_Energy, &from_set);
    fill_with_units_from(Quantity::Reactive_Energy, &to_set);

    // 1 kvarh is 1kwh
    test_si_convert(1.0, 1.0, Unit::KVARH, "kvarh", Unit::KWH, "kvarh", Quantity::Reactive_Energy, &from_set, &to_set);
    test_si_convert(1.0, 1.0, Unit::KWH, "kvarh", Unit::KVARH, "kvarh", Quantity::Reactive_Energy, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Reactive_Energy);

    // Test apparent energy kvah unit: kvah
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Apparent_Energy);
    fill_with_units_from(Quantity::Apparent_Energy, &from_set);
    fill_with_units_from(Quantity::Apparent_Energy, &to_set);

    // 1 kvah is 1kwh
    test_si_convert(1.0, 1.0, Unit::KVAH, "kvah", Unit::KWH, "kvah", Quantity::Apparent_Energy, &from_set, &to_set);
    test_si_convert(1.0, 1.0, Unit::KWH, "kvah", Unit::KVAH, "kvah", Quantity::Apparent_Energy, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Apparent_Energy);

    // Test volume units: m3 l
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Volume);
    fill_with_units_from(Quantity::Volume, &from_set);
    fill_with_units_from(Quantity::Volume, &to_set);

    test_si_convert(1, 1000.0, Unit::M3, "m3", Unit::L, "l", Quantity::Volume, &from_set, &to_set);
    test_si_convert(1, 1.0/1000.0, Unit::L, "l", Unit::M3, "m3", Quantity::Volume, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Volume);

    // Test voltage unit: v
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Voltage);
    fill_with_units_from(Quantity::Voltage, &from_set);
    fill_with_units_from(Quantity::Voltage, &to_set);

    test_si_convert(1, 1, Unit::Volt, "v", Unit::Volt, "v", Quantity::Voltage, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Voltage);

    // Test power unit: kw
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Power);
    fill_with_units_from(Quantity::Power, &from_set);
    fill_with_units_from(Quantity::Power, &to_set);

    test_si_convert(1, 1000, Unit::KW, "kw", Unit::W, "w", Quantity::Power, &from_set, &to_set);
    test_si_convert(1000, 1, Unit::W, "w", Unit::KW, "kw", Quantity::Power, &from_set, &to_set);

    test_si_convert(1, double(1.0)/3600.0, Unit::JH, "jh", Unit::W, "w", Quantity::Power, &from_set, &to_set);
    test_si_convert(double(1.0)/3600.0, 1, Unit::W, "w", Unit::JH, "jh", Quantity::Power, &from_set, &to_set);

    test_si_convert(1, double(1000.0)/3600.0, Unit::MJH, "mjh", Unit::KW, "kw", Quantity::Power, &from_set, &to_set);
    test_si_convert(double(1000.0)/3600.0, 1, Unit::KW, "kw", Unit::MJH, "mjh", Quantity::Power, &from_set, &to_set);

    // Test the non-linear conversion between dBm and W.
    test_si_convert(-1.2, -1.2, Unit::DBM, "dbm", Unit::DBM, "dbm", Quantity::Power, &from_set, &to_set);
    test_si_convert(0, 0.001, Unit::DBM, "dbm", Unit::W, "w", Quantity::Power, &from_set, &to_set);
    test_si_convert(0.001, 0, Unit::W, "w", Unit::DBM, "dbm", Quantity::Power, &from_set, &to_set);

    test_si_convert(0, 0.000001, Unit::DBM, "dbm", Unit::KW, "kw", Quantity::Power, &from_set, &to_set);
    test_si_convert(0.000001, 0, Unit::KW, "kw", Unit::DBM, "dbm", Quantity::Power, &from_set, &to_set);

    test_si_convert(0.003, 34.771212547196626, Unit::KW, "kw", Unit::DBM, "dbm", Quantity::Power, &from_set, &to_set);

    // The power variant is m3ch.
    test_si_convert(99.0, 99.0, Unit::M3CH, "m3ch", Unit::M3CH, "m3ch", Quantity::Power, &from_set, &to_set);

    test_expected_failed_si_convert(Unit::M3CH, Unit::KW, Quantity::Power);

    check_units_tested(from_set, to_set, Quantity::Power);

    // Test reactive power kvar unit: kvar
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Reactive_Power);
    fill_with_units_from(Quantity::Reactive_Power, &from_set);
    fill_with_units_from(Quantity::Reactive_Power, &to_set);

    // 1 kvar is 1kw
    test_si_convert(1.0, 1.0, Unit::KVAR, "kvar", Unit::KW, "kvar", Quantity::Reactive_Power, &from_set, &to_set);
    test_si_convert(1.0, 1.0, Unit::KW, "kvar", Unit::KVAR, "kvar", Quantity::Reactive_Power, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Reactive_Power);

    // Test apparent power kva unit: kva
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Apparent_Power);
    fill_with_units_from(Quantity::Apparent_Power, &from_set);
    fill_with_units_from(Quantity::Apparent_Power, &to_set);

    // 1 kva is 1kw
    test_si_convert(1.0, 1.0, Unit::KVA, "kva", Unit::KW, "kva", Quantity::Apparent_Power, &from_set, &to_set);
    test_si_convert(1.0, 1.0, Unit::KW, "kva", Unit::KVA, "kva", Quantity::Apparent_Power, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Apparent_Power);

    // Test volume flow units: m3h lh
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Flow);
    fill_with_units_from(Quantity::Flow, &from_set);
    fill_with_units_from(Quantity::Flow, &to_set);

    test_si_convert(1, 1000.0, Unit::M3H, "m3h", Unit::LH, "lh", Quantity::Flow, &from_set, &to_set);
    test_si_convert(1000.0, 1.0, Unit::LH, "lh", Unit::M3H, "m3h", Quantity::Flow, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Flow);

    // Test amount of substance: mol
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::AmountOfSubstance);
    fill_with_units_from(Quantity::AmountOfSubstance, &from_set);
    fill_with_units_from(Quantity::AmountOfSubstance, &to_set);

    test_si_convert(1.1717, 1.1717, Unit::MOL, "mol", Unit::MOL, "mol", Quantity::AmountOfSubstance, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::AmountOfSubstance);

    // Test luminous intensity: cd
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::LuminousIntensity);
    fill_with_units_from(Quantity::LuminousIntensity, &from_set);
    fill_with_units_from(Quantity::LuminousIntensity, &to_set);

    test_si_convert(1.1717, 1.1717, Unit::CD, "cd", Unit::CD, "cd", Quantity::LuminousIntensity, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::LuminousIntensity);

    // Test relative humidity: rh
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::RelativeHumidity);
    fill_with_units_from(Quantity::RelativeHumidity, &from_set);
    fill_with_units_from(Quantity::RelativeHumidity, &to_set);

    test_si_convert(1.1717, 1.1717, Unit::RH, "rh", Unit::RH, "rh", Quantity::RelativeHumidity, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::RelativeHumidity);

    // Test heat cost allocation: hca
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::HCA);
    fill_with_units_from(Quantity::HCA, &from_set);
    fill_with_units_from(Quantity::HCA, &to_set);

    test_si_convert(11717, 11717, Unit::HCA, "hca", Unit::HCA, "hca", Quantity::HCA, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::HCA);

    // Test pressure: bar pa
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Pressure);
    fill_with_units_from(Quantity::Pressure, &from_set);
    fill_with_units_from(Quantity::Pressure, &to_set);

    test_si_convert(1.1717, 117170, Unit::BAR, "bar", Unit::PA, "pa", Quantity::Pressure, &from_set, &to_set);
    test_si_convert(1.1717, 1.1717e-05, Unit::PA, "pa", Unit::BAR, "bar", Quantity::Pressure, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Pressure);

    // Test frequency: hz
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Frequency);
    fill_with_units_from(Quantity::Frequency, &from_set);
    fill_with_units_from(Quantity::Frequency, &to_set);

    test_si_convert(440, 440, Unit::HZ, "hz", Unit::HZ, "hz", Quantity::Frequency, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Frequency);

    // Test counter: counter
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Dimensionless);
    fill_with_units_from(Quantity::Dimensionless, &from_set);
    fill_with_units_from(Quantity::Dimensionless, &to_set);

    test_si_convert(2211717, 2211717, Unit::COUNTER, "counter", Unit::FACTOR, "counter", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(2211717, 2211717, Unit::FACTOR, "counter", Unit::COUNTER, "counter", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(2211717, 2211717, Unit::NUMBER, "counter", Unit::COUNTER, "counter", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(2211717, 2211717, Unit::FACTOR, "counter", Unit::NUMBER, "counter", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(22, 0.22, Unit::PERCENTAGE, "pct", Unit::NUMBER, "counter", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(0.22, 22, Unit::NUMBER, "counter", Unit::PERCENTAGE, "pct", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(222, 0.000222, Unit::PPM, "ppm", Unit::NUMBER, "counter", Quantity::Dimensionless, &from_set, &to_set);
    test_si_convert(1.234, 1234000.0, Unit::NUMBER, "counter", Unit::PPM, "ppm", Quantity::Dimensionless, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Dimensionless);

    // Test angles: deg rad
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    q_set.erase(Quantity::Angle);
    fill_with_units_from(Quantity::Angle, &from_set);
    fill_with_units_from(Quantity::Angle, &to_set);

    test_si_convert(180, 3.1415926535897931l, Unit::DEGREE, "deg", Unit::RADIAN, "rad", Quantity::Angle, &from_set, &to_set);
    test_si_convert(3.1415926535897931l, 180, Unit::RADIAN, "rad", Unit::DEGREE, "deg", Quantity::Angle, &from_set, &to_set);

    check_units_tested(from_set, to_set, Quantity::Angle);

    // Test point in time units: ut utc lt
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    // I do not know how to handle the point in time units yet.
    // Mark them as tested....
    q_set.erase(Quantity::PointInTime);

    // Test text unit: text
    /////////////////////////////////////////////////////////////////////////////////////////////////////

    // I do not know how to handle the text quantity yet.
    // Mark it as tested....
    q_set.erase(Quantity::Text);
    q_set.erase(Quantity::Hex);

    // I do not know how to handle the flags quantity yet.
    // Mark it as tested....
    q_set.erase(Quantity::Flags);

    check_quantities_tested(q_set);
}


void test_formulas_building_consts()
{
    unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());
    double v, expected;

    f->doConstant(Unit::KWH, 17);
    f->doConstant(Unit::KWH, 1);
    f->doAddition(SI_KWH);
    v = f->calculate(Unit::KWH);
    if (v != 18.0)
    {
        printf("ERROR in test formula 1 expected 18.0 but got %lf\n", v);
    }

    f->clear();
    f->doConstant(Unit::KWH, 10);
    v = f->calculate(Unit::MJ);
    if (v != 36.0)
    {
        printf("ERROR in test formula 2 expected 36.0 but got %lf\n", v);
    }

    f->clear();
    f->doConstant(Unit::GJ, 10);
    f->doConstant(Unit::MJ, 10);
    f->doAddition(SI_GJ);
    v = f->calculate(Unit::GJ);
    if (v != 10.01)
    {
        printf("ERROR in test formula 3 expected 10.01 but got %lf\n", v);
    }

    f->clear();
    f->doConstant(Unit::C, 10);
    f->doConstant(Unit::C, 20);
    f->doAddition(SI_C);
    f->doConstant(Unit::C, 22);
    f->doAddition(SI_C);
    v = f->calculate(Unit::C);
    if (v != 52)
    {
        printf("ERROR in test formula 4 expected 52 but got %lf\n", v);
    }

    f->clear();
    f->doConstant(Unit::Month, 2);
    f->doConstant(Unit::COUNTER, 3);
    f->doMultiplication();
    v = f->calculate(Unit::Month);
    if (v != 6)
    {
        printf("ERROR in test formula 5 expected 6 but got %g\n", v);
    }

    f->clear();
    f->doConstant(Unit::UnixTimestamp, 3600*24*11); // mon 12 jan 1970 01:00:00 CET
    f->doConstant(Unit::Second, 9);
    f->doAddition(SIUnit(Unit::UnixTimestamp));
    v = f->calculate(Unit::UnixTimestamp);
    expected = 3600*24*11+9;
    if (v != expected)
    {
        printf("ERROR in test formula 6 expected %g but got %g\n", expected, v);
    }

    f->clear();
    f->doConstant(Unit::UnixTimestamp, 3600*24*11); // mon 12 jan 1970 01:00:00 CET
    f->doConstant(Unit::Month, 1);
    f->doAddition(SIUnit(Unit::UnixTimestamp));
    v = f->calculate(Unit::UnixTimestamp);
    expected = 3600*24*(31+11); // mon 12 feb 1970 01:00:00 CET
    if (v != expected)
    {
        printf("ERROR in test formula 7 expected %g but got %g\n", expected, v);
    }
}

void test_formulas_building_meters()
{
    unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());

    ////////////////////////////////////////////////////////////////////////////////////////////////////

    {
        MeterInfo mi;
        assert(lookupDriverInfo("multical21"));
        mi.parse("testur", "multical21", "12345678", "");
        shared_ptr<Meter> meter = createMeter(&mi);
        FieldInfo *fi_flow = meter->findFieldInfo("min_flow_temperature_last_month", Quantity::Temperature);
        FieldInfo *fi_ext = meter->findFieldInfo("min_external_temperature_last_month", Quantity::Temperature);
        assert(fi_flow != NULL);
        assert(fi_ext != NULL);

        vector<uchar> frame;
        hex2bin("2a442d2c785634121B168d2091d37cac217f2d7802ff207100041308190000441308190000615B1f616713", &frame);

        Telegram t;
        MeterKeys mk;
        t.parse(frame, &mk, true);

        vector<Address> addresses;
        bool match;
        meter->handleTelegram(t.about, frame, true, &addresses, &match, &t);

        f->clear();
        f->setMeter(meter.get());

        f->doMeterField(Unit::C, fi_flow);
        double v = f->calculate(Unit::C);
        if (v != 31)
        {
            printf("ERROR in test formula 5 expected 31 but got %lf\n", v);
        }

        f->clear();
        f->setMeter(meter.get());

        f->doMeterField(Unit::C, fi_flow);
        f->doMeterField(Unit::C, fi_ext);
        f->doAddition(SIUnit(Unit::C));
        v = f->calculate(Unit::C);
        if (v != 50)
        {
            printf("ERROR in test formula 6 expected 50 but got %lf\n", v);
        }

        // Check that trying to add a field reference expecting a non-convertible unit, will fail!
//        f->clear();
//        assert(false == f->doField(Unit::M3, meter.get(), fi_flow));
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////////

    {
        MeterInfo mi;
        mi.parse("testur", "ebzwmbe", "22992299", "");
        shared_ptr<Meter> meter = createMeter(&mi);
        FieldInfo *fi_p1 = meter->findFieldInfo("current_power_consumption_phase1", Quantity::Power);
        FieldInfo *fi_p2 = meter->findFieldInfo("current_power_consumption_phase2", Quantity::Power);
        FieldInfo *fi_p3 = meter->findFieldInfo("current_power_consumption_phase3", Quantity::Power);
        assert(fi_p1 != NULL);
        assert(fi_p2 != NULL);
        assert(fi_p3 != NULL);

        vector<uchar> frame;
        hex2bin("5B445a149922992202378c20f6900f002c25Bc9e0000BBBBBBBBBBBBBBBB72992299225a140102f6003007102f2f040330f92a0004a9ff01ff24000004a9ff026a29000004a9ff03460600000dfd11063132333435362f2f2f2f2f2f", &frame);

        Telegram t;
        MeterKeys mk;
        t.parse(frame, &mk, true);

        vector<Address> id;
        bool match;
        meter->handleTelegram(t.about, frame, true, &id, &match, &t);

        unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());

        f->clear();
        f->setMeter(meter.get());

        f->doMeterField(Unit::KW, fi_p1);
        f->doMeterField(Unit::KW, fi_p2);
        f->doAddition(SI_KW);
        f->doMeterField(Unit::KW, fi_p3);
        f->doAddition(SI_KW);

        double v = f->calculate(Unit::KW);
        if (v != 0.21679)
        {
            printf("ERROR in test formula 7 expected 0.21679 but got %lf\n", v);
        }
    }
}

void test_formula_tree(FormulaImplementation *f, Meter *m, string formula, string tree)
{
    f->clear();
    f->parse(m, formula);
    string t = f->tree();
    if (t != tree)
    {
        printf("ERROR when parsing \"%s\" expected tree to be \"%s\"\nbut got \"%s\"\n",
               formula.c_str(), tree.c_str(), t.c_str());
    }
}

void test_formula_value(FormulaImplementation *f, Meter *m, string formula, double val, Unit unit)
{
    f->clear();

    bool ok = f->parse(m, formula);
    assert(ok);

    double v = f->calculate(unit);
    debug("(formula) %s\n", f->tree().c_str());

    if (v != val)
    {
        printf("ERROR when evaluating \"%s\"\nERROR expected %.17g but got %.17g\n", formula.c_str(), val, v);
    }
}

void test_formula_error(FormulaImplementation *f, Meter *m, string formula, Unit unit, string errors)
{
    f->clear();

    bool ok = f->parse(m, formula);
    string es = f->errors();
    if (es != errors)
    {
        printf("ERROR when parsing \"%s\"\nExpected errors:\n%sBut got errors:\n%s",
               formula.c_str(),
               errors.c_str(),
               f->errors().c_str());
    }
    assert(!ok);
}

double totime(int year, int month = 1, int day = 1, int hour = 0, int min = 0, int sec = 0)
{
    struct tm date {};

    date.tm_year  = year-1900;
    date.tm_mon   = month-1;
    date.tm_mday  = day;
    date.tm_hour = hour;
    date.tm_min = min;
    date.tm_sec = sec;

    // This t timestamp is dependent on the local time zone.
    time_t t = mktime(&date);
    /*
    // Extract the local time zone.
    struct tm tz_adjust {};
    localtime_r(&t, &tz_adjust);

    // if tm_gmtoff is zero, then we are in Greenwich!
    // if tm_gmtoff is 3600 then we are in Stockholm!
    // Now adjust the t timestamp so that we execute this this, as if we are in Greenwich.
    // This way, the test will work wherever in the world we run it.
    t -= tz_adjust.tm_gmtoff;
    */
    return (double)t;
}

void test_datetime(FormulaImplementation *f, string formula, int year, int month=1, int day=1, int hour=0, int min=0, int sec=0)
{
    f->clear();
    double expected = totime(year,month,day,hour,min,sec);
    f->parse(NULL, formula);
    if (!f->valid())
    {
        printf("%s\n", f->errors().c_str());
    }

    double v = f->calculate(Unit::UnixTimestamp);
    if (v != expected)
    {
        time_t t = v;
        struct tm time {};
        localtime_r(&t, &time);
        string gs = strdatetimesec(&time);

        printf("ERROR Expected datetime %.17g %04d-%02d-%02d %02d:%02d:%02d "
               "but got %.17g (%s) when testing \"%s\"\n",
               expected, year, month, day, hour, min, sec,
               v, gs.c_str(), formula.c_str());
    }
}

void test_time(FormulaImplementation *f, string formula, int hour=0, int min=0, int sec=0)
{
    f->clear();
    double expected = hour*3600+min*60+sec;
    f->parse(NULL, formula);
    if (!f->valid())
    {
        printf("%s\n", f->errors().c_str());
    }

    double v = f->calculate(Unit::Second);
    if (v != expected)
    {
        printf("ERROR Expected time %.17g but got %.17g when testing %s %02d:%02d.%02d\n",
               expected, v, formula.c_str(), hour, min, sec);
    }
}

void test_formulas_datetimes()
{
    unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());

    test_datetime(f.get(), "'2022-02-02'", 2022, 02, 02);
    test_datetime(f.get(), "'2021-02-28'", 2021, 02, 28);

    test_datetime(f.get(), "'1970-01-01 01:00:00'", 1970, 01, 01, 01, 00, 00);
    test_datetime(f.get(), "'1970-01-01 01:00'", 1970, 01, 01, 01, 00);
    test_datetime(f.get(), "'1970-01-01'", 1970, 01, 01);

    test_time(f.get(), "'00:15'", 0, 15, 0);
    test_time(f.get(), "'00:00:16'", 0, 0, 16);

    test_datetime(f.get(), "'2022-01-01 00:00:00' + 1s", 2022,1,1,0,0,1);
    test_datetime(f.get(), "'1971-10-01 02:17' +7d+1h+2min+1s", 1971, 10, 8, 3, 19, 1);

    test_datetime(f.get(), "'2000-01-01' + 1month", 2000, 2, 1);
    test_datetime(f.get(), "'2020-12-31' + 2month", 2021, 2, 28);
    test_datetime(f.get(), "'2020-12-31' - 10month", 2020, 2, 29);
    test_datetime(f.get(), "'2021-01-31' - 1month",  2020, 12,31);
    test_datetime(f.get(), "'2021-01-31' - 2month",  2020, 11, 30);
    test_datetime(f.get(), "'2021-01-31' - 24month", 2019, 1, 31);
    test_datetime(f.get(), "'2021-01-31' + 24month", 2023, 1, 31);
    test_datetime(f.get(), "'2021-01-31' + 22month", 2022, 11, 30);

    test_datetime(f.get(), "'2021-01-31' + 2y", 2023, 01, 31);
    test_datetime(f.get(), "'2000-01-01' + 24y + 5month + 3d", 2024, 6, 4);

    // 2020 was a leap year.
    test_datetime(f.get(), "'2021-02-28' -12month", 2020,2,29);
    // 2000 was a leap year %100=0 but %400=0 overrides.
    test_datetime(f.get(), "'2001-02-28' -12month", 2000, 2, 29);
    // 2100 is not a leap year since %100=0 and not overriden %400 != 0.
    test_datetime(f.get(), "'2000-02-29' +(12month * 100counter)", 2100,2,28);

    // A month or year shift that does not fit an int, or a timestamp too far away, is a missing
    // value. The fuzzer fed such a corrupt date register to the month formula of mkradio3.
    const char *too_far[] = {
        "'2000-01-01' + ((1000000counter * 1000000counter * 1000000counter) * 1month)",
        "'2000-01-01' - ((1000000counter * 1000000counter * 1000000counter) * 1month)",
        "'2000-01-01' + ((1000000counter * 1000000counter) * 1y)",
        "('2000-01-01' + ((1000000counter * 1000000counter * 1000000counter) * 1s)) + 1month",
    };
    for (const char *formula : too_far)
    {
        f->clear();
        f->parse(NULL, formula);
        if (!f->valid())
        {
            printf("ERROR formula \"%s\" is not valid: %s\n", formula, f->errors().c_str());
        }
        double v = f->calculate(Unit::UnixTimestamp);
        if (!std::isnan(v))
        {
            printf("ERROR expected a missing value (nan) but got %.17g when testing \"%s\"\n", v, formula);
        }
    }
}

void test_formulas_parsing_1()
{
    MeterInfo mi;
    mi.parse("testur", "ebzwmbe", "22992299", "");
    shared_ptr<Meter> meter = createMeter(&mi);

    vector<uchar> frame;
    hex2bin("5B445a149922992202378c20f6900f002c25Bc9e0000BBBBBBBBBBBBBBBB72992299225a140102f6003007102f2f040330f92a0004a9ff01ff24000004a9ff026a29000004a9ff03460600000dfd11063132333435362f2f2f2f2f2f", &frame);

    Telegram t;
    MeterKeys mk;
    t.parse(frame, &mk, true);

    vector<Address> id;
    bool match;
    meter->handleTelegram(t.about, frame, true, &id, &match, &t);

    unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());

    test_formula_value(f.get(), meter.get(),
                       "10 kwh + 100 kwh",
                       110,
                       Unit::KWH);

    test_formula_value(f.get(), meter.get(),
                       "current_power_consumption_phase1_kw + "
                       "current_power_consumption_phase2_kw + "
                       "current_power_consumption_phase3_kw + "
                       "100 kw",
                       100.21679,
                       Unit::KW);

    test_formula_tree(f.get(), meter.get(),
                      "5 c + 7 c + 10 c",
                      "<ADD <ADD <CONST 5 c[1c]Temperature> <CONST 7 c[1c]Temperature> > <CONST 10 c[1c]Temperature> >");

    test_formula_tree(f.get(), meter.get(),
                      "(5 c + 7 c) + 10 c",
                      "<ADD <ADD <CONST 5 c[1c]Temperature> <CONST 7 c[1c]Temperature> > <CONST 10 c[1c]Temperature> >");

    test_formula_tree(f.get(), meter.get(),
                      "5 c + (7 c + 10 c)",
                      "<ADD <CONST 5 c[1c]Temperature> <ADD <CONST 7 c[1c]Temperature> <CONST 10 c[1c]Temperature> > >");

    test_formula_tree(f.get(), meter.get(),
                      "sqrt(22 m * 22 m)",
                      "<SQRT <TIMES <CONST 22 m[1m]Length> <CONST 22 m[1m]Length> > >");

}

void test_formulas_parsing_2()
{
    MeterInfo mi;
    mi.parse("testur", "em24", "66666666", "");
    shared_ptr<Meter> meter = createMeter(&mi);

    vector<uchar> frame;
    hex2bin("35442D2C6666666633028D2070806A0520B4D378_0405F208000004FB82753F00000004853C0000000004FB82F53CCA01000001FD1722", &frame);

    Telegram t;
    MeterKeys mk;
    t.parse(frame, &mk, true);

    vector<Address> id;
    bool match;
    meter->handleTelegram(t.about, frame, true, &id, &match, &t);

    unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());

    test_formula_value(f.get(), meter.get(),
                       "total_energy_consumption_kwh + 18 kwh",
                       247,
                       Unit::KWH);
}

void test_formulas_multiply_constants()
{
    FormulaImplementation fi;

    test_formula_value(&fi, NULL, "100.5 counter * 22 kwh", 2211, Unit::KWH);
    test_formula_value(&fi, NULL, "5 kw * 10 h", 50, Unit::KWH);
    test_formula_value(&fi, NULL, "5000 v * 10 a * 700 h", 35000, Unit::KVAH);
}

void test_formulas_divide_constants()
{
    FormulaImplementation fi;

    test_formula_value(&fi, NULL, "22 kwh / 11 h", 2, Unit::KW);
}

void test_formulas_sqrt_constants()
{
    FormulaImplementation fi;

    test_formula_value(&fi, NULL, "sqrt(22 m * 22 m)", 22, Unit::M);
    test_formula_value(&fi, NULL, "sqrt((2 kwh * 2 kwh) + (3 kvarh * 3 kvarh))", 3.6055512754639891, Unit::KVAH);
}

void test_formulas_date_constants()
{
    FormulaImplementation fi;

//    test_formula_value(&fi, NULL, "2022-01-01 + 1 month", "2022-02-01");
}

void test_formulas_errors()
{
    {
        MeterInfo mi;
        mi.parse("testur", "em24", "66666666", "");

        auto meter = createMeter(&mi);
        auto formula = unique_ptr<FormulaImplementation>(new FormulaImplementation());

        test_formula_error(formula.get(), meter.get(),
                           "10 kwh + 20 kw", Unit::KWH,
                           "Cannot add [kwh|Energy|3.6×10⁶kgm²s⁻²] to [kw|Power|1000kgm²s⁻³]!\n"
                           "10 kwh + 20 kw\n"
                           "       ^~~~~\n");
    }

}

void test_formulas_dventries()
{
    FormulaImplementation fi;

    DVEntry dve;
    dve.storage_nr = 17;
    dve.tariff_nr = 3;
    dve.subunit_nr = 2;

    unique_ptr<FormulaImplementation> f = unique_ptr<FormulaImplementation>(new FormulaImplementation());

    string s = "(storage_counter - 12 counter) *  tariff_counter - subunit_counter";
    f->parse(NULL, s);

    f->setDVEntry(&dve);
    double v = f->calculate(Unit::COUNTER);

    if (v != 13.0)
    {
        printf("ERROR when calculating:\n%s\nExpected: %g but got: %g\n",
               s.c_str(),
               13.0,
               v);
    }

    dve.storage_nr = 18;
    dve.tariff_nr = 0;
    dve.subunit_nr = 0;

    s = "(storage_counter - 8counter) / 2counter";
    f->parse(NULL, s);

    f->setDVEntry(&dve);
    v = f->calculate(Unit::COUNTER);

    if (v != 5.0)
    {
        printf("ERROR when calculating:\n%s\nExpected: %g but got: %g\n",
               s.c_str(),
               5.0,
               v);
    }

}

void test_formulas_stringinterpolation()
{
    DVEntry dve;
    dve.storage_nr = 17;
    dve.tariff_nr = 3;
    dve.subunit_nr = 2;

    unique_ptr<StringInterpolator> f = unique_ptr<StringInterpolator>(new StringInterpolatorImplementation());

    string p = "history_{storage_counter-12counter}_value";
    f->parse(NULL, p);
    string s = f->apply(NULL, &dve);
    string e = "history_5_value";

    if (s != e)
    {
        printf("ERROR when interpolating\n%s\nExpected: %s but got: %s\n",
               p.c_str(),
               e.c_str(),
               s.c_str());
    }

    p = "{storage_counter}_{tariff_counter}_{2counter*subunit_counter}";
    f->parse(NULL, p);
    s = f->apply(NULL, &dve);
    e = "17_3_4";

    if (s != e)
    {
        printf("ERROR when interpolating\n%s\nExpected: %s but got: %s\n",
               p.c_str(),
               e.c_str(),
               s.c_str());
    }

}

void test_formulas_rounding()
{
    FormulaImplementation fi;

    test_formula_value(&fi, NULL, "round(100.542 kwh)", 101, Unit::KWH);
    test_formula_value(&fi, NULL, "round(100.492 kwh)", 100, Unit::KWH);
}

void test_formulas_extended_ops()
{
    FormulaImplementation fi;

    test_formula_value(&fi, NULL, "7counter % 4counter", 3, Unit::COUNTER);
    test_formula_value(&fi, NULL, "2counter ** 3counter", 8, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter << 4counter", 48, Unit::COUNTER);
    test_formula_value(&fi, NULL, "48counter >> 4counter", 3, Unit::COUNTER);
    test_formula_value(&fi, NULL, "floor(100.999 kwh)", 100, Unit::KWH);
    test_formula_value(&fi, NULL, "ceil(100.001 kwh)", 101, Unit::KWH);

    // Comparison operators — return 1.0 (true) or 0.0 (false)
    test_formula_value(&fi, NULL, "3counter == 3counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter == 4counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter != 4counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter != 3counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "2counter < 3counter",  1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter < 3counter",  0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "4counter < 3counter",  0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter > 2counter",  1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter > 3counter",  0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "2counter > 3counter",  0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter <= 3counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "2counter <= 3counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "4counter <= 3counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter >= 3counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "3counter >= 2counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "2counter >= 3counter", 0, Unit::COUNTER);

    // Bitwise operators
    test_formula_value(&fi, NULL, "12counter & 10counter",  8, Unit::COUNTER); // 1100 & 1010 = 1000
    test_formula_value(&fi, NULL, "12counter | 10counter", 14, Unit::COUNTER); // 1100 | 1010 = 1110
    test_formula_value(&fi, NULL, "12counter ^ 10counter",  6, Unit::COUNTER); // 1100 ^ 1010 = 0110

    // Logical operators
    test_formula_value(&fi, NULL, "1counter && 1counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "1counter && 0counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "0counter && 1counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "0counter && 0counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "1counter || 0counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "0counter || 1counter", 1, Unit::COUNTER);
    test_formula_value(&fi, NULL, "0counter || 0counter", 0, Unit::COUNTER);
    test_formula_value(&fi, NULL, "1counter || 1counter", 1, Unit::COUNTER);

    // Combined: check mkradio3 year_rollover logic directly
    // curr_month(4) < prev_month(12) => 1 => rollover
    test_formula_value(&fi, NULL, "(4counter < 12counter) || ((4counter == 12counter) && (27counter < 31counter))", 1, Unit::COUNTER);
    // same month, same day => 0 => no rollover
    test_formula_value(&fi, NULL, "(12counter < 12counter) || ((12counter == 12counter) && (31counter < 31counter))", 0, Unit::COUNTER);
    // same month, curr_day > prev_day => 0 => no rollover
    test_formula_value(&fi, NULL, "(12counter < 12counter) || ((12counter == 12counter) && (31counter < 15counter))", 0, Unit::COUNTER);
}

void test_dynamic_loading()
{
    VIFRange vr = toVIFRange("Date");

    if (vr != VIFRange::Date)
    {
        printf("ERROR in dynamic loading got %s but expected %s!\n",
               toString(vr), toString(VIFRange::Date));
    }

    vr = toVIFRange("DateTime");

    if (vr != VIFRange::DateTime)
    {
        printf("ERROR in dynamic loading got %s but expected %s!\n",
               toString(vr), toString(VIFRange::DateTime));
    }
}

void check_seen(int nr, int64_t now, bool expected)
{
    vector<uchar> frame = { 0x03, 0x44, (uchar)(nr >> 8), (uchar)(nr & 0xff) };
    bool seen = seenThisTelegramBefore(frame, now);
    if (seen != expected)
    {
        printf("ERROR in ignore duplicates, telegram %d at %d expected seen %d but got %d!\n",
               nr, (int)now, expected, seen);
    }
}

void test_ignore_duplicates()
{
    setIgnoreDuplicatesTimeLimit(300);

    // A meter that always sends the same telegram gets a telegram through every 300 seconds,
    // the dropped telegrams do not extend the time.
    check_seen(1, 1000, false);
    check_seen(1, 1000, true);
    check_seen(1, 1200, true);
    check_seen(1, 1299, true);
    check_seen(1, 1300, false);
    check_seen(1, 1599, true);
    check_seen(1, 1600, false);

    // The last 100 telegrams are remembered.
    for (int i = 0; i < 100; ++i) check_seen(1000+i, 5000, false);
    for (int i = 0; i < 100; ++i) check_seen(1000+i, 5001, true);
    // One more telegram pushes out the oldest, but not the second oldest.
    check_seen(2000, 5002, false);
    check_seen(1001, 5002, true);
    check_seen(1000, 5002, false);

    setIgnoreDuplicatesTimeLimit(DEFAULT_IGNORE_DUPLICATES_TIME_LIMIT);
}

void test_response_waiter()
{
    ResponseWaiter rw("test_response_waiter");
    int value = -1;

    // A response that arrives before the wait is entered must not be lost.
    rw.expect();
    if (!rw.respond(7)) printf("ERROR in response waiter, expected response was not delivered!\n");
    if (!rw.wait(1000, &value) || value != 7)
    {
        printf("ERROR in response waiter, early response was lost, got value %d!\n", value);
    }

    // A response that nobody expects is ignored, and does not satisfy the next wait.
    if (rw.respond(8)) printf("ERROR in response waiter, unexpected response was delivered!\n");
    rw.expect();
    if (rw.wait(50, &value)) printf("ERROR in response waiter, wait returned without a response!\n");

    // A response with another id than the expected one is ignored.
    rw.expect(5);
    if (rw.respond(0, 6)) printf("ERROR in response waiter, response with wrong id was delivered!\n");
    if (!rw.respond(0, 5)) printf("ERROR in response waiter, response with expected id was not delivered!\n");
    if (!rw.wait(1000, NULL)) printf("ERROR in response waiter, response with expected id was lost!\n");

    // A response delivered by another thread wakes the waiting thread.
    value = -1;
    rw.expect();
    std::thread responder([&rw]()
    {
        usleep(20*1000);
        rw.respond(1);
    });
    bool ok = rw.wait(5000, &value);
    responder.join();
    if (!ok || value != 1)
    {
        printf("ERROR in response waiter, response from other thread was lost, got value %d!\n", value);
    }
}
