#include <ncurses.h>
#include <dirent.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>

#define MAX_PATH 4096
#define MAX_FILES 1001
#define MAX_CACHE 50

int copy_directory(const char *src, const char *dest);
int copy_file(const char *src, const char *dest);
int delete_directory(const char *path);
off_t get_dir_size_recursive(const char *path, int depth, char visited_paths[][MAX_PATH], int *visited_count);
off_t get_dir_size(const char *path);
char* format_size(off_t size, char *buf, size_t buf_size);
void load_directory();
void draw_ui();



typedef struct {
    char name[MAX_PATH];
    int is_dir;
    off_t size;
    time_t last_accessed;
} FileEntry;

typedef struct {
    char path[MAX_PATH];
    off_t size;
    time_t last_updated;
    time_t last_accessed;
    int valid;
} DirCache;

char current_path[MAX_PATH];
FileEntry file_list[MAX_FILES];
int file_count = 0;
int selected = 0;
int offset = 0;

DirCache dir_cache[MAX_CACHE];

// NEW: Operation state
typedef enum {
    OP_NONE,
    OP_COPY,
    OP_MOVE,
    OP_DELETE,
    OP_CONFIRM_DELETE
} Operation;

Operation current_op = OP_NONE;
int source_idx = -1;  // Index of file to operate on

// Helper: Check if file is hidden
int is_hidden(const char *name) {
    return name[0] == '.';
}

// NEW: Check if path is a symlink
int is_symlink(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

// NEW: Recursive directory copy
int copy_directory(const char *src, const char *dest) {
    struct stat st;
    if (stat(src, &st) != 0) return -1;

    // Create destination directory
    if (mkdir(dest, st.st_mode) != 0 && errno != EEXIST) {
        return -1;
    }

    DIR *dir = opendir(src);
    if (!dir) return -1;

    struct dirent *entry;
    char src_path[MAX_PATH], dest_path[MAX_PATH];

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

        snprintf(src_path, sizeof(src_path), "%s/%s", src, entry->d_name);
        snprintf(dest_path, sizeof(dest_path), "%s/%s", dest, entry->d_name);

        if (entry->d_type == DT_DIR) {
            if (copy_directory(src_path, dest_path) != 0) {
                closedir(dir);
                return -1;
            }
        } else {
            if (copy_file(src_path, dest_path) != 0) {
                closedir(dir);
                return -1;
            }
        }
    }

    closedir(dir);
    return 0;
}

// NEW: Copy a single file
int copy_file(const char *src, const char *dest) {
    int src_fd = open(src, O_RDONLY);
    if (src_fd < 0) return -1;

    struct stat st;
    if (fstat(src_fd, &st) != 0) {
        close(src_fd);
        return -1;
    }

    int dest_fd = open(dest, O_WRONLY | O_CREAT | O_TRUNC, st.st_mode);
    if (dest_fd < 0) {
        close(src_fd);
        return -1;
    }

    char buffer[8192];
    ssize_t bytes_read;
    while ((bytes_read = read(src_fd, buffer, sizeof(buffer))) > 0) {
        if (write(dest_fd, buffer, bytes_read) != bytes_read) {
            close(src_fd);
            close(dest_fd);
            return -1;
        }
    }

    close(src_fd);
    close(dest_fd);
    return 0;
}

// NEW: Recursive directory deletion
int delete_directory(const char *path) {
    DIR *dir = opendir(path);
    if (!dir) return -1;

    struct dirent *entry;
    char full_path[MAX_PATH];

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

        snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);

        if (entry->d_type == DT_DIR) {
            if (delete_directory(full_path) != 0) {
                closedir(dir);
                return -1;
            }
        } else {
            if (unlink(full_path) != 0) {
                closedir(dir);
                return -1;
            }
        }
    }

    closedir(dir);
    return rmdir(path);
}

// NEW: Calculate directory size with recursion limit and loop detection
off_t get_dir_size_recursive(const char *path, int depth, char visited_paths[][MAX_PATH], int *visited_count) {
    if (depth > 10) return 0;

    for (int i = 0; i < *visited_count; i++) {
        if (strcmp(visited_paths[i], path) == 0) {
            return 0;
        }
    }

    if (*visited_count < 100) {
        strcpy(visited_paths[*visited_count], path);
        (*visited_count)++;
    }

    DIR *dir = opendir(path);
    if (!dir) return 0;

    off_t total = 0;
    struct dirent *entry;
    struct stat st;
    char full_path[MAX_PATH];

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (is_hidden(entry->d_name)) continue;

        snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);

        if (is_symlink(full_path)) continue;

        if (stat(full_path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                total += get_dir_size_recursive(full_path, depth + 1, visited_paths, visited_count);  // FIXED: removed &
            } else {
                total += st.st_size;
            }
        }
    }

    closedir(dir);

    for (int i = 0; i < *visited_count; i++) {
        if (strcmp(visited_paths[i], path) == 0) {
            for (int j = i; j < *visited_count - 1; j++) {
                strcpy(visited_paths[j], visited_paths[j + 1]);
            }
            (*visited_count)--;
            break;
        }
    }

    return total;
}

// NEW: Get directory size with caching
off_t get_dir_size(const char *path) {
    for (int i = 0; i < MAX_CACHE; i++) {
        if (dir_cache[i].valid && strcmp(dir_cache[i].path, path) == 0) {
            dir_cache[i].last_accessed = time(NULL);
            return dir_cache[i].size;
        }
    }

    char visited_paths[100][MAX_PATH];
    int visited_count = 0;
    off_t size = get_dir_size_recursive(path, 0, visited_paths, &visited_count);

    int oldest_idx = 0;
    time_t oldest_time = time(NULL);
    int empty_slot = -1;

    for (int i = 0; i < MAX_CACHE; i++) {
        if (!dir_cache[i].valid) {
            empty_slot = i;
            break;
        }
        if (dir_cache[i].last_accessed < oldest_time) {
            oldest_time = dir_cache[i].last_accessed;
            oldest_idx = i;
        }
    }

    int idx = (empty_slot != -1) ? empty_slot : oldest_idx;
    strcpy(dir_cache[idx].path, path);
    dir_cache[idx].size = size;
    dir_cache[idx].last_updated = time(NULL);
    dir_cache[idx].valid = 1;
    dir_cache[idx].last_accessed = time(NULL);

    return size;
}

// Helper: Format size in human-readable format
char* format_size(off_t size, char *buf, size_t buf_size) {
    if (size < 0) {
        snprintf(buf, buf_size, "N/A");
        return buf;
    }
    if (size < 1024) {
        snprintf(buf, buf_size, "%ld B", size);
    } else if (size < 1024 * 1024) {
        snprintf(buf, buf_size, "%.1f KB", size / 1024.0);
    } else if (size < 1024 * 1024 * 1024) {
        snprintf(buf, buf_size, "%.1f MB", size / (1024.0 * 1024.0));
    } else {
        snprintf(buf, buf_size, "%.1f GB", size / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

void load_directory() {
    DIR *dir = opendir(current_path);
    if (!dir) {
        getcwd(current_path, sizeof(current_path));
        dir = opendir(current_path);
        if (!dir) return;
    }

    file_count = 0;

    if (strcmp(current_path, "/") != 0) {
        strcpy(file_list[file_count].name, "..");
        file_list[file_count].is_dir = 1;
        file_list[file_count].size = 0;
        file_count++;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && file_count < MAX_FILES - 1) {
        if (strcmp(entry->d_name, ".") == 0) continue;
        if (is_hidden(entry->d_name)) continue;

        strcpy(file_list[file_count].name, entry->d_name);

        char full_path[MAX_PATH];
        snprintf(full_path, sizeof(full_path), "%s/%s", current_path, entry->d_name);

        struct stat st;
        if (stat(full_path, &st) == 0) {
            file_list[file_count].is_dir = S_ISDIR(st.st_mode);
            if (file_list[file_count].is_dir) {
                file_list[file_count].size = get_dir_size(full_path);
            } else {
                file_list[file_count].size = st.st_size;
            }
        } else {
            file_list[file_count].is_dir = 0;
            file_list[file_count].size = -1;
        }

        file_count++;
    }
    closedir(dir);

    for (int i = 1; i < file_count - 1; i++) {
        for (int j = i + 1; j < file_count; j++) {
            if (file_list[i].is_dir < file_list[j].is_dir) {
                FileEntry tmp = file_list[i];
                file_list[i] = file_list[j];
                file_list[j] = tmp;
            }
        }
    }

    if (selected >= file_count) selected = file_count - 1;
    if (selected < 0) selected = 0;
    offset = 0;
}

void draw_ui() {
    clear();

    int max_y, max_x;
    getmaxyx(stdscr, max_y, max_x);

    // === Header ===
    attron(A_REVERSE | A_BOLD);
    mvprintw(0, 0, " Terminal File Manager - %s ", current_path);
    for (int i = strlen(current_path) + 28; i < max_x; i++) {
        mvaddch(0, i, ' ');
    }
    attroff(A_REVERSE | A_BOLD);

    // === File List ===
    int list_height = max_y - 2;

    for (int i = 0; i < list_height && (offset + i) < file_count; i++) {
        int idx = offset + i;
        char size_str[32];
        const char *prefix = file_list[idx].is_dir ? "[DIR] " : "      ";

        format_size(file_list[idx].size, size_str, sizeof(size_str));

        int max_name_width = max_x - strlen(prefix) - strlen(size_str) - 2;
        if (max_name_width < 10) max_name_width = 10;

        char display_name[MAX_PATH];
        if (strlen(file_list[idx].name) > (size_t)max_name_width) {
            strncpy(display_name, file_list[idx].name, max_name_width - 3);
            strcpy(display_name + max_name_width - 3, "...");
        } else {
            strcpy(display_name, file_list[idx].name);
        }

        char line[512];
        snprintf(line, sizeof(line), "%s%-*s %s", 
                 prefix, max_name_width, display_name, size_str);

        if (idx == selected) {
            attron(A_REVERSE);
            mvprintw(i + 1, 0, "%s", line);
            attroff(A_REVERSE);
        } else {
            mvprintw(i + 1, 0, "%s", line);
        }
    }

    // Clear leftover lines
    for (int i = file_count - offset; i < list_height; i++) {
        mvprintw(i + 1, 0, "%*s", max_x, " ");
    }

    // === Footer ===
    attron(A_DIM);
    char footer[512];
    if (current_op == OP_CONFIRM_DELETE) {
        snprintf(footer, sizeof(footer), "Confirm delete '%s'? (y/N)", file_list[selected].name);
    } else {
        strcpy(footer, " ↑↓/j/k: Navigate | Enter: Open | c: Copy | m: Move | d: Delete | q: Quit");
    }
    mvprintw(max_y - 1, 0, "%s", footer);
    attroff(A_DIM);

    refresh();
}

int main() {
    for (int i = 0; i < MAX_CACHE; i++) {
        dir_cache[i].valid = 0;
    }

    if (!getcwd(current_path, sizeof(current_path))) {
        strcpy(current_path, "/");
    }

    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    nodelay(stdscr, FALSE);

    load_directory();

    int ch;
    while ((ch = getch()) != 'q') {
        switch (ch) {
            case KEY_UP:
            case 'k':
                if (selected > 0) selected--;
                break;
            case KEY_DOWN:
            case 'j':
                if (selected < file_count - 1) selected++;
                break;
            case KEY_NPAGE:
                selected += 15;
                if (selected >= file_count) selected = file_count - 1;
                break;
            case KEY_PPAGE:
                selected -= 15;
                if (selected < 0) selected = 0;
                break;
            case 10: // Enter
            case KEY_RIGHT:
                if (current_op == OP_NONE) {
                    if (selected < file_count) {
                        if (strcmp(file_list[selected].name, "..") == 0) {
                            char *last_slash = strrchr(current_path, '/');
                            if (last_slash && last_slash > current_path) {
                                *last_slash = '\0';
                            } else {
                                strcpy(current_path, "/");
                            }
                            if (chdir(current_path) != 0) {
                                getcwd(current_path, sizeof(current_path));
                            }
                            load_directory();
                        } else if (file_list[selected].is_dir) {
                            char new_path[MAX_PATH];
                            snprintf(new_path, sizeof(new_path), "%s/%s",
                                     current_path, file_list[selected].name);
                            if (chdir(new_path) == 0) {
                                getcwd(current_path, sizeof(current_path));
                                load_directory();
                            }
                        }
                    }
                }
                break;
                
            // NEW: File Operations
            case 'd':  // Delete
                if (current_op == OP_NONE && selected < file_count && 
                    strcmp(file_list[selected].name, "..") != 0) {
                    current_op = OP_CONFIRM_DELETE;
                }
                break;
            case 'y':  // Confirm delete
                if (current_op == OP_CONFIRM_DELETE) {
                    char full_path[MAX_PATH];
                    snprintf(full_path, sizeof(full_path), "%s/%s", 
                             current_path, file_list[selected].name);

                    int result;
                    if (file_list[selected].is_dir) {
                        result = delete_directory(full_path);
                    } else {
                        result = unlink(full_path);
                    }

                    if (result == 0) {
                        load_directory();  // Refresh directory
                    }
                    current_op = OP_NONE;
                }
                break;
            case 'c':  // Copy
                if (current_op == OP_NONE && selected < file_count && 
                    strcmp(file_list[selected].name, "..") != 0) {
                    source_idx = selected;
                    current_op = OP_COPY;
                }
                break;
            case 'm':  // Move
                if (current_op == OP_NONE && selected < file_count && 
                    strcmp(file_list[selected].name, "..") != 0) {
                    source_idx = selected;
                    current_op = OP_MOVE;
                }
                break;
            case 'N':  // Cancel operation
            case 'n':
                current_op = OP_NONE;
                break;
        }

        // Handle operations
        if (current_op == OP_COPY || current_op == OP_MOVE) {
            if (selected < file_count && 
                strcmp(file_list[selected].name, "..") != 0 && 
                !file_list[selected].is_dir) {  // Only copy/move to non-directories
                
                char src_path[MAX_PATH];
                char dest_path[MAX_PATH];
                
                snprintf(src_path, sizeof(src_path), "%s/%s", 
                         current_path, file_list[source_idx].name);
                snprintf(dest_path, sizeof(dest_path), "%s/%s", 
                         current_path, file_list[selected].name);

                int result = 0;
                if (current_op == OP_COPY) {
                    if (file_list[source_idx].is_dir) {
                        result = copy_directory(src_path, dest_path);
                    } else {
                        result = copy_file(src_path, dest_path);
                    }
                } else if (current_op == OP_MOVE) {
                    result = rename(src_path, dest_path);
                }

                if (result == 0) {
                    load_directory();
                }
                current_op = OP_NONE;
            }
        }

        // Handle cancel
        if (ch != 'y' && current_op == OP_CONFIRM_DELETE && 
            (ch == 'n' || ch == 27 || ch == 'N')) {  // 'n' or ESC
            current_op = OP_NONE;
        }

        int max_y, max_x;
        getmaxyx(stdscr, max_y, max_x);
        int visible_lines = max_y - 2;

        if (selected >= offset + visible_lines) {
            offset = selected - visible_lines + 1;
        }
        if (selected < offset) {
            offset = selected;
        }
        if (offset < 0) offset = 0;
        if (offset >= file_count) offset = file_count - 1;

        draw_ui();
    }

    endwin();
    return 0;
}