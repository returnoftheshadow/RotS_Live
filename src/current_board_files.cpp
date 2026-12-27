#include "current_board_files.h"

#include "boards.h"
#include "utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Expand the message straight into the file: '\n' -> "<br>", '\r' dropped.
 * Written a character at a time (stdio buffers it) so an arbitrarily long
 * post cannot overflow a fixed staging buffer -- a post with enough line
 * breaks used to crash the server here. */
void write_board_message_html(FILE* ht_fl, const char* text, int len)
{
    for (int j = 0; j < len; j++) {
        if (text[j] == '\r' || text[j] == '\0')
            continue;
        if (text[j] == '\n')
            fputs("<br>", ht_fl);
        else
            putc(text[j], ht_fl);
    }
}

// Writes the binary board file and companion HTML index/body files (or unlinks when empty).
// Bug: if ind_fl failed to open (NULL) and ht_fl also fails to open, calls fclose(ind_fl) on NULL.
void CurrentBoardFiles::save(board_info_type& board)
{
    FILE* fl;
    FILE *ht_fl, *ind_fl;
    int i, no_html;
    char *tmp1 = 0, *tmp2 = 0;
    char ht_name[100];

    if (!board.num_of_msgs) {
        unlink(board.filename);
        return;
    }

    if (!(fl = fopen(board.filename, "wb"))) {
        perror("Error writing board");
        return;
    }
    no_html = 0;

    //   strcpy(ht_name, FILENAME);
    sprintf(ht_name, "%s/%s.index", BOARD_HTML_DIR, board.short_name);
    //   strcat(ht_name, ".index");

    if (!(ind_fl = fopen(ht_name, "w+")))
        no_html = 1;

    //   strcpy(ht_name, FILENAME);
    //   strcat(ht_name, ".html");
    sprintf(ht_name, "%s/%s.html", BOARD_HTML_DIR, board.short_name);
    if (!(ht_fl = fopen(ht_name, "w+"))) {
        no_html = 1;
        fclose(ind_fl);
    }

    fwrite(&(board.num_of_msgs), sizeof(int), 1, fl);
    fwrite(&(board.last_message), sizeof(int), 1, fl);

    if (!no_html) {
        fprintf(ind_fl, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>%s</title></head><br>\n\r",
            board.title);
        fprintf(ht_fl, "<HTML>\n\r<BODY>\n\r<head>\n\r<title>%s</title></head><br>\n\r<dt>%s</dt><br><hr><br>",
            board.title, board.title);
    }
    for (i = 0; i < board.num_of_msgs; i++) {
        if ((tmp1 = board.msg_index[i].heading))
            board.msg_index[i].heading_len = strlen(tmp1) + 1;
        else
            board.msg_index[i].heading_len = 0;

        if (board.msg_index[i].slot_num < 0 || board.msg_index[i].slot_num >= INDEX_SIZE || (!(tmp2 = msg_storage[board.msg_index[i].slot_num])))
            board.msg_index[i].message_len = 0;
        else
            board.msg_index[i].message_len = strlen(tmp2) + 1;

        fwrite(&(board.msg_index[i]), sizeof(struct board_msginfo), 1, fl);

        if (!no_html) {

            fprintf(ind_fl, "<A HREF=\"%s.html#Message%d\">Message %3d, %s</a><br>\n\r",
                board.short_name, board.msg_index[i].msg_num, board.msg_index[i].msg_num,
                (tmp1) ? tmp1 : "No title");
            fprintf(ht_fl, "<b><u><A NAME=\"Message%d\">Message %3d, %s</A></u></b><BR>", board.msg_index[i].msg_num, board.msg_index[i].msg_num,
                (tmp1) ? tmp1 : "No title");

            if (tmp2)
                write_board_message_html(ht_fl, tmp2, board.msg_index[i].message_len);
            fprintf(ht_fl, "<br><br>");
        }

        if (tmp1)
            fwrite(tmp1, sizeof(char), board.msg_index[i].heading_len, fl);
        if (tmp2)
            fwrite(tmp2, sizeof(char), board.msg_index[i].message_len, fl);
    }

    fclose(fl);

    if (!no_html) {
        fclose(ind_fl);
        fclose(ht_fl);
    }
}

// Reads persisted posts from filename into msg_index and msg_storage, resetting on corruption.
// Bug: error returns that call clear_posts() exit without closing fl.
void CurrentBoardFiles::load(board_info_type& board)
{
    FILE* fl;
    int i, len1 = 0, len2 = 0;
    char *tmp1 = 0, *tmp2 = 0;

    if (!(fl = fopen(board.filename, "rb"))) {
        perror("Error reading board");
        return;
    }
    fread(&(board.num_of_msgs), sizeof(int), 1, fl);
    fread(&(board.last_message), sizeof(int), 1, fl);
    if (board.num_of_msgs < 1 || board.num_of_msgs > board.max_of_msgs) {
        log("SYSERR: Board file corrupt (load).  Resetting.");
        board.clear_posts();
        unlink(board.filename);
        return;
    }

    for (i = 0; i < board.num_of_msgs; i++) {
        fread(&(board.msg_index[i]), sizeof(struct board_msginfo), 1, fl);
        if (!(len1 = board.msg_index[i].heading_len)) {
            log("SYSERR: Board file corrupt!(load)  Resetting.");
            board.clear_posts();
            unlink(board.filename);
            return;
        }
        CREATE(tmp1, char, len1);
        if (!tmp1) {
            log("SYSERR: Error - malloc failed for board header");
            exit(1);
        }

        fread(tmp1, sizeof(char), len1, fl);
        board.msg_index[i].heading = tmp1;

        // Bug: an entry saved with no body (message_len 0) keeps its on-disk slot_num without
        // reserving it, so find_slot() can give that slot to another post; reading or removing
        // this entry then shows or frees that post's text.
        if ((len2 = board.msg_index[i].message_len)) {
            if ((board.msg_index[i].slot_num = find_slot()) == -1) {
                log("SYSERR: Out of slots booting board!  Resetting..");
                board.clear_posts();
                unlink(board.filename);
                return;
            }
            CREATE(tmp2, char, len2);
            if (!tmp2) {
                log("SYSERR: malloc failed for board text");
                exit(1);
            }
            fread(tmp2, sizeof(char), len2, fl);
            msg_storage[board.msg_index[i].slot_num] = tmp2;
        }
    }

    fclose(fl);
}
