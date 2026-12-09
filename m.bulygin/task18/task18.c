#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pwd.h>
#include <grp.h>
#include <sys/types.h>
#include <sys/stat.h>

#define SIX_MONTHS (6L * 30 * 24 * 60 * 60)

/* Одна строка будущей таблицы: все поля уже в виде текста */
struct Entry
{
    char mode[11];
    char links[16];
    char owner[32];
    char group[32];
    char size[32];
    char date[32];
    char name[256];
};

char file_type(mode_t mode)
{
    if (S_ISDIR(mode))
        return 'd';
    if (S_ISREG(mode))
        return '-';
    return '?';
}

void file_mode(mode_t mode, char *buf)
{
    buf[0] = file_type(mode);
    buf[1] = (mode & S_IRUSR) ? 'r' : '-';
    buf[2] = (mode & S_IWUSR) ? 'w' : '-';
    buf[3] = (mode & S_IXUSR) ? 'x' : '-';
    buf[4] = (mode & S_IRGRP) ? 'r' : '-';
    buf[5] = (mode & S_IWGRP) ? 'w' : '-';
    buf[6] = (mode & S_IXGRP) ? 'x' : '-';
    buf[7] = (mode & S_IROTH) ? 'r' : '-';
    buf[8] = (mode & S_IWOTH) ? 'w' : '-';
    buf[9] = (mode & S_IXOTH) ? 'x' : '-';
    buf[10] = '\0';
}

void base_name(const char *path, char *buf, size_t size)
{
    size_t end = strlen(path);
    size_t start;
    size_t n;

    while (end > 1 && path[end - 1] == '/')
    {
        end--;
    }

    start = end;

    while (start > 0 && path[start - 1] != '/')
    {
        start--;
    }

    if (start == end)
    {
        start = 0;
    }

    n = end - start;

    if (n >= size)
    {
        n = size - 1;
    }

    memcpy(buf, path + start, n);
    buf[n] = '\0';
}

/* Заполняет entry данными о файле. Возвращает -1 при ошибке. */
int fill_entry(const char *path, struct Entry *e)
{
    struct stat st;
    struct passwd *pw;
    struct group *gr;
    time_t now;

    if (lstat(path, &st) == -1)
    {
        perror(path);
        return -1;
    }

    file_mode(st.st_mode, e->mode);

    sprintf(e->links, "%lu", (unsigned long)st.st_nlink);

    pw = getpwuid(st.st_uid);
    if (pw != NULL)
        sprintf(e->owner, "%.31s", pw->pw_name);
    else
        sprintf(e->owner, "%ld", (long)st.st_uid);

    gr = getgrgid(st.st_gid);
    if (gr != NULL)
        sprintf(e->group, "%.31s", gr->gr_name);
    else
        sprintf(e->group, "%ld", (long)st.st_gid);

    /* Размер только у обычных файлов, у каталогов и прочих — пусто */
    if (S_ISREG(st.st_mode))
        sprintf(e->size, "%lld", (long long)st.st_size);
    else
        e->size[0] = '\0';

    now = time(NULL);
    if (st.st_mtime > now - SIX_MONTHS && st.st_mtime <= now)
        strftime(e->date, sizeof(e->date), "%b %e %H:%M", localtime(&st.st_mtime));
    else
        strftime(e->date, sizeof(e->date), "%b %e  %Y", localtime(&st.st_mtime));

    base_name(path, e->name, sizeof(e->name));

    return 0;
}

void update_width(int *width, const char *s)
{
    int len = (int)strlen(s);

    if (len > *width)
        *width = len;
}

int main(int argc, char *argv[])
{
    char *dot[] = { "." };
    char **paths;
    int count;
    struct Entry *entries;
    int n = 0;
    int status = 0;
    int i;

    int w_links = 0;
    int w_owner = 0;
    int w_group = 0;
    int w_size = 0;
    int w_date = 0;

    /* Без аргументов — текущий каталог, как ls -ld */
    if (argc < 2)
    {
        paths = dot;
        count = 1;
    }
    else
    {
        paths = argv + 1;
        count = argc - 1;
    }

    entries = malloc(count * sizeof(struct Entry));
    if (entries == NULL)
    {
        perror("malloc");
        exit(1);
    }

    /* Проход 1: собираем данные и ищем самую широкую строку в каждой колонке */
    for (i = 0; i < count; i++)
    {
        if (fill_entry(paths[i], &entries[n]) == -1)
        {
            status = 1;
            continue;
        }

        update_width(&w_links, entries[n].links);
        update_width(&w_owner, entries[n].owner);
        update_width(&w_group, entries[n].group);
        update_width(&w_size, entries[n].size);
        update_width(&w_date, entries[n].date);
        n++;
    }

    /* Проход 2: печатаем таблицу. Числа — вправо, имена — влево. */
    for (i = 0; i < n; i++)
    {
        printf("%s %*s %-*s %-*s %*s %-*s %s\n",
               entries[i].mode,
               w_links, entries[i].links,
               w_owner, entries[i].owner,
               w_group, entries[i].group,
               w_size,  entries[i].size,
               w_date,  entries[i].date,
               entries[i].name);
    }

    free(entries);
    return status;
}
