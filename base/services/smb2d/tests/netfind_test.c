/* Lists the servers of the network this runs on, or finds one by name.
 * gcc -o netfind_test netfind_test.c ../netfind.c */
#include <stdio.h>
#include "../netfind.h"

int main(int argc, char **argv)
{
    net_server s[32];
    char a[64];
    int i, n;

    net_init();
    for (i = 1; i < argc; i++) {
        n = net_find_server(argv[i], a, sizeof(a));
        printf("%s: %s\n", argv[i], n ? a : "nobody");
    }
    if (argc < 2) {
        n = net_list_servers(s, 32, 2500);
        for (i = 0; i < n; i++)
            printf("\\\\%s  %s  (%s)\n", s[i].name, s[i].address, s[i].about);
        printf("%d found\n", n);
    }
    return 0;
}
