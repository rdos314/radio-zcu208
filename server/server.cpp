/*
 * Receives the records from the ZCU208 on a Windows PC, see record.h.
 *
 *   server               Shows a summary once per second
 *   server -p            Writes the records as text to standard output
 *   server -w file       Also saves them in a file
 *   server -r file       Writes a saved file as text to standard output, and ends
 *
 * Select "TCP" for "Linux out" on the front panel. The board finds the server by itself if
 * they are on the same network.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "record.h"

#define BUFFER_SIZE         0x400000
#define REPORT_MS           1000
#define ANNOUNCE_MS         1000

static volatile bool stop = false;

static bool print_records = false;
static FILE *save_file = NULL;

/* Data that has been received but not handled */
static std::vector<char> buffer(BUFFER_SIZE);
static size_t used;
static bool started;            // struct stream_start has been received

/* Since the last report */
struct band_stat
{
    long long records;
    long long continuous;
    struct AdcHeader last;
};

static struct band_stat band_stat[2];
static long long byte_count;

static BOOL WINAPI on_break(DWORD type)
{
    (void)type;
    stop = true;
    return TRUE;
}

/* Handles the complete records in the buffer. False if the data is wrong. */
static bool handle_data(void)
{
    const struct AdcHeader *header;
    struct stream_start start;
    struct band_stat *stat;
    size_t at = 0;
    size_t size;

    if (!started)
    {
        if (used < sizeof(start))
            return true;

        memcpy(&start, buffer.data(), sizeof(start));
        if (start.magic != STREAM_MAGIC || start.version != STREAM_VERSION)
        {
            fprintf(stderr, "Not the right program or version\n");
            return false;
        }
        started = true;
        at = sizeof(start);
    }

    while (used - at >= BLOCK_SIZE)
    {
        header = (const struct AdcHeader *)(buffer.data() + at);
        size = (size_t)(header->blocks + 1) * BLOCK_SIZE;

        if (!record_valid(header))
        {
            fprintf(stderr, "Invalid data\n");
            return false;
        }
        if (used - at < size)
            break;

        stat = &band_stat[header->freq > 100000 ? 1 : 0];
        stat->records++;
        if (header->flags & FLAG_CONTINUOUS)
            stat->continuous++;
        stat->last = *header;

        if (print_records)
            record_print(header);
        if (save_file && fwrite(header, 1, size, save_file) != size)
        {
            fprintf(stderr, "Cannot write to the file, so it is closed\n");
            fclose(save_file);
            save_file = NULL;
        }
        at += size;
    }

    memmove(buffer.data(), buffer.data() + at, used - at);
    used -= at;
    return true;
}

static void clear_stat(void)
{
    memset(band_stat, 0, sizeof(band_stat));
    byte_count = 0;
}

static void report(double seconds)
{
    static const char *const name[2] = { "Low ", "High" };
    const struct AdcHeader *last;
    int band;

    if (save_file)
        fflush(save_file);

    if (print_records)
        fflush(stdout);
    else
    {
        printf("%.1f MB/s", (double)byte_count / seconds / 1000000.0);
        for (band = 0; band < 2; band++)
        {
            printf("  |  %s %.0f/s", name[band], (double)band_stat[band].records / seconds);
            if (band_stat[band].records)
            {
                last = &band_stat[band].last;
                printf(", %.0f%% continuous, last %.3f MHz %.1f deg",
                       100.0 * (double)band_stat[band].continuous / (double)band_stat[band].records,
                       (double)last->freq / 1000.0, (double)(uint16_t)last->angle * 360.0 / 65536.0);
            }
        }
        printf("\n");
        fflush(stdout);
    }
    clear_stat();
}

/* Receives until the board disconnects */
static void run_client(SOCKET client)
{
    ULONGLONG last = GetTickCount64();
    ULONGLONG now;
    struct timeval wait;
    fd_set set;
    int count;

    used = 0;
    started = false;
    clear_stat();

    while (!stop)
    {
        FD_ZERO(&set);
        FD_SET(client, &set);
        wait.tv_sec = 0;
        wait.tv_usec = 200000;

        if (select(0, &set, NULL, NULL, &wait) > 0)
        {
            // A record is much smaller than the buffer, so there is always space
            count = recv(client, buffer.data() + used, (int)(buffer.size() - used), 0);
            if (count <= 0)
                break;
            used += (size_t)count;
            byte_count += count;
            if (!handle_data())
                break;
        }

        now = GetTickCount64();
        if (now - last >= REPORT_MS)
        {
            report((double)(now - last) / 1000.0);
            last = now;
        }
    }

    if (save_file)
        fflush(save_file);
    fflush(stdout);
}

/* Sends the announcement on all networks of the PC */
static void send_announce(void)
{
    struct announce msg = { ANNOUNCE_MAGIC, STREAM_VERSION, RECORD_PORT };
    ULONG size = 0;
    IP_ADAPTER_ADDRESSES *list;
    IP_ADAPTER_ADDRESSES *adapter;
    IP_ADAPTER_UNICAST_ADDRESS *unicast;
    struct sockaddr_in from;
    struct sockaddr_in to;
    ULONG mask;
    SOCKET sock;
    BOOL on = TRUE;

    GetAdaptersAddresses(AF_INET, 0, NULL, NULL, &size);
    std::vector<char> data(size + 0x1000);
    size = (ULONG)data.size();
    list = (IP_ADAPTER_ADDRESSES *)data.data();
    if (GetAdaptersAddresses(AF_INET, 0, NULL, list, &size) != NO_ERROR)
        return;

    for (adapter = list; adapter; adapter = adapter->Next)
    {
        if (adapter->OperStatus != IfOperStatusUp)
            continue;

        for (unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next)
        {
            if (ConvertLengthToIpv4Mask(unicast->OnLinkPrefixLength, &mask) != NO_ERROR)
                continue;

            from = *(struct sockaddr_in *)unicast->Address.lpSockaddr;
            from.sin_port = 0;
            to = from;
            to.sin_port = htons(RECORD_PORT);
            to.sin_addr.s_addr |= ~mask;

            sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (sock == INVALID_SOCKET)
                continue;
            setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof(on));
            if (bind(sock, (struct sockaddr *)&from, sizeof(from)) == 0)
                sendto(sock, (const char *)&msg, sizeof(msg), 0, (struct sockaddr *)&to, sizeof(to));
            closesocket(sock);
        }
    }
}

static int run_server(void)
{
    WSADATA wsa;
    SOCKET listener;
    SOCKET client;
    struct sockaddr_in addr;
    struct timeval wait;
    fd_set set;
    char name[INET_ADDRSTRLEN];
    BOOL on = TRUE;
    int size = BUFFER_SIZE;
    int len;

    if (WSAStartup(MAKEWORD(2, 2), &wsa))
        return 1;

    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(RECORD_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on, sizeof(on));
    setsockopt(listener, SOL_SOCKET, SO_RCVBUF, (const char *)&size, sizeof(size));     // Inherited
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) || listen(listener, 1))
    {
        fprintf(stderr, "Cannot use TCP port %d. Is the server already running?\n", RECORD_PORT);
        return 1;
    }

    fprintf(stderr, "Waiting for the board on port %d. Ctrl+C ends.\n", RECORD_PORT);

    while (!stop)
    {
        send_announce();

        FD_ZERO(&set);
        FD_SET(listener, &set);
        wait.tv_sec = ANNOUNCE_MS / 1000;
        wait.tv_usec = (ANNOUNCE_MS % 1000) * 1000;
        if (select(0, &set, NULL, NULL, &wait) <= 0)
            continue;

        len = sizeof(addr);
        client = accept(listener, (struct sockaddr *)&addr, &len);
        if (client == INVALID_SOCKET)
            continue;

        setsockopt(client, SOL_SOCKET, SO_KEEPALIVE, (const char *)&on, sizeof(on));
        fprintf(stderr, "Connected: %s\n", inet_ntop(AF_INET, &addr.sin_addr, name, sizeof(name)));
        run_client(client);
        closesocket(client);
        fprintf(stderr, "Disconnected\n");
    }

    closesocket(listener);
    WSACleanup();
    return 0;
}

static int print_file(const char *name)
{
    FILE *file = fopen(name, "rb");
    size_t count;
    bool ok = true;

    if (!file)
    {
        perror(name);
        return 1;
    }

    print_records = true;
    started = true;
    while (ok && !stop && (count = fread(buffer.data() + used, 1, buffer.size() - used, file)) > 0)
    {
        used += count;
        ok = handle_data();
    }
    fclose(file);

    // The last record can be cut off if the server was not ended with Ctrl+C
    if (ok && !stop && used)
        fprintf(stderr, "The last record is not complete\n");
    return ok ? 0 : 1;
}

static int usage(void)
{
    fprintf(stderr, "server [-p] [-w file]   Receives the records from the board\n"
                    "  -p        Writes them as text to standard output\n"
                    "  -w file   Saves them in a file. An old file is replaced.\n"
                    "server -r file          Writes a saved file as text\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *save_name = NULL;
    int res;
    int i;

    SetConsoleCtrlHandler(on_break, TRUE);

    if (argc == 3 && strcmp(argv[1], "-r") == 0)
        return print_file(argv[2]);

    for (i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "-p") == 0)
            print_records = true;
        else if (strcmp(argv[i], "-w") == 0 && i + 1 < argc)
            save_name = argv[++i];
        else
            return usage();
    }

    if (save_name)
    {
        save_file = fopen(save_name, "wb");
        if (!save_file)
        {
            perror(save_name);
            return 1;
        }
    }

    res = run_server();

    if (save_file)
        fclose(save_file);
    return res;
}
