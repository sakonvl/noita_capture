/* delay.c - how many frames does an ffmpeg decoder swallow before frame k comes out? delay <stream.h264 with AUDs> <frame bytes> <command> */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c, char **v)
{
    FILE *f = fopen(v[1], "rb"); size_t n, i, last = 0; unsigned char *d; int fb = atoi(v[2]), k = 0, got = 0; long long out = 0; DWORD t0, w, av; char *scrap = malloc(1 << 20);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE }; HANDLE ir, iw, or, ow; STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi;
    (void)c; fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); d = malloc(n); fread(d, 1, n, f);
    CreatePipe(&ir, &iw, &sa, 1 << 16); CreatePipe(&or, &ow, &sa, 1 << 22);
    SetHandleInformation(iw, 1, 0); SetHandleInformation(or, 1, 0);
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = ir; si.hStdOutput = ow; si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    t0 = GetTickCount();  /* argv 4: 1 = print every step */
    if (!CreateProcessA(NULL, v[3], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { puts("spawn failed"); return 1; }
    CloseHandle(ir); CloseHandle(ow);                            /* so that writing fails when ffmpeg has ended */
    for (i = 4; i < n && k < 40; i++) if (d[i] == 9 && d[i-1] == 1 && !d[i-2] && !d[i-3] && i > 8) {
        size_t cut = d[i-4] ? i - 3 : i - 4;
        if (!WriteFile(iw, d + last, cut - last, &w, NULL)) { printf("ffmpeg ended "); break; } last = cut; k++;
        { int m; for (m = 0; m < (k == 1 ? 60 : 12); m++) { Sleep(5); while (PeekNamedPipe(or, NULL, 0, NULL, &av, NULL) && av) { ReadFile(or, scrap, 1 << 20, &w, NULL); out += w; } } }
        if (out / fb > got || k <= 2) { got = (int)(out / fb); printf("%d>%d ", k, got); }
    }
    printf(" | fed %d, out %d, %lu ms\n", k, got, GetTickCount() - t0);
    TerminateProcess(pi.hProcess, 0); return 0;
}
