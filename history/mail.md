# Historical comments from `src/mail.h` and `src/mail.cpp`

Verbatim pre-2026 developer comments archived from `src/mail.h` and `src/mail.cpp` to keep
the source readable without losing RotS design and engineering history. These notes are
historical snapshots and are not authoritative for current behavior.

## mail-header-configuration-notes

- **Source:** `src/mail.h` (command constants, lines `21-26` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/* INSTALLATION INSTRUCTIONS in MAIL.C */

/* You can modify the following constants to fit your own MUD.  */

/* command numbers of the "mail", "check", and "receive" commands
   in your interpreter. */
```

## block-size-sizing-note

- **Source:** `src/mail.h` (`BLOCK_SIZE`, lines `47-60` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/* NOTE:  Make sure that your block size is big enough -- if not,
   HEADER_BLOCK_DATASIZE will end up negative.  This is a bad thing.
   Check the define below to make sure it is >0 when choosing values
   for NAME_SIZE and BLOCK_SIZE.  100 is a nice round number for
   BLOCK_SIZE and is the default ... why bother trying to change it
   anyway?

   The mail system will always allocate disk space in chunks of size
   BLOCK_SIZE.
*/

/* USER CHANGABLE DEFINES ABOVE **
***************************************************************************
**   DON'T TOUCH DEFINES BELOW  */
```

## header-block-type-separation

- **Source:** `src/mail.h` (`struct header_block_type_d`, lines `85-88` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/* note: next_block is part of header_blk in a data block; we can't combine
   them here because we have to be able to differentiate a data block from a
   header block when booting mail system.
*/
```

## mail-system-installation-and-origin

- **Source:** `src/mail.cpp` (file header, lines `11-85` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/******* MUD MAIL SYSTEM MAIN FILE ***************************************

NOTE - Copied with ammendments from Circle v.3 beta

Written by Jeremy Elson (jelson@server.cs.jhu.edu)

INSTALLATION INSTRUCTIONS
-------------------------

0.  Change your makefile so that mail.c is compiled and linked into the MUD.

1.  Edit mail.h and change the constants to your personal preferences.

2.  Create a room in your MUD designated as the Post Office and create a
    mobile to be used as the postmaster; in spec_assign.c, assign the function
    "postmaster" to your mailman MOB.

3.  In db.h, define MAIL_FILE as the mail file's filename.

4.  In db.c, define an int called no_mail to indicate whether the mail
    system is active or not.  Include mail.h in db.c.  Somewhere in the mud's
    bootup sequence, call the mail system's boot-up function like this:

        log("Booting mail system.");
        if (!scan_file()) {
           log("   Mail system error -- mail system disabled!");
           no_mail = 1;
        }

5.  In structs.h, define a player ACT flag called PLR_MAILING.  If your MUD
    has a flag to indicate whether or not the player is writing (i.e. on
    the board) change PLR_WRITING (in this file) to the name of your writing
    flag.  If your mud has no writing flag, change (PLR_MAILING | PLR_WRITING)
    (in this file) to simply PLR_MAILING.

6.  Include mail.h in interpreter.c.  As a character is logging in, make
    sure to clear the PLR_MAILING bit (and PLR_WRITING bit, if necessary)
    right after the character is loaded (this happens after the name is
    entered).  This prevents strange things from happening in case a player
    cuts their link while writing mail.

7.  Include mail.h in modify.c.  In the function string_add in modify.c,
    make the following modification:

        if (terminator)	{
           if (!d->connected && (IS_FLAGGED(d->character, PLR_MAILING))) {
              store_mail(d->name, d->character->player.name, *d->str);
              RELEASE(*d->str);
              RELEASE(d->str);
              RELEASE(d->name);
              d->name = 0;
              SEND_TO_Q("Message sent!\n\r", d);
              if (!IS_NPC(d->character))
                 REMOVE_BIT(d->character->specials.act, PLR_MAILING | PLR_WRITING);
           }

           d->str = 0;
           if (d->connected == CON_EXDSCR) {
              SEND_TO_Q(MENU, d);
                . . . . .

END OF INSTALLATION INSTRUCTIONS

Note: you may notice some similarity in this mail system to another mail
system written for Alex(?) MUD.  Originally, I had intended to use their
low-level mail system and write my own interface for it, but I later
found that their mail system didn't work (or I wasn't using it correctly :)).
So, I wrote my own low-level system with the same function names so that
the interface I had just written would work with it.

Bottom line -- all code you see below was written by me.

Send comments, bug reports, etc. to jelson@server.cs.jhu.edu

*/
```

## store-mail-original-note

- **Source:** `src/mail.cpp` (`store_mail`, lines `290-293` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/* STORE_MAIL  */
/* call store_mail to store mail.  (hard, huh? :-) )  Pass 3 pointers..
   who the mail is to (name), who it's from (name), and a pointer to the
   actual message text.			*/
```

## store-mail-block-chaining-design

- **Source:** `src/mail.cpp` (`store_mail`, lines `353-365` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
    /* if, after 1 header block and 1 data block there is STILL
           part of the message left to write to the file, keep writing
           the new data blocks and rewriting the old data blocks to reflect
           where the next block is.  Yes, this is kind of a hack, but if
           the block size is big enough it won't matter anyway.  Hopefully,
           MUD players won't pour their life stories out into the Mud Mail
           System anyway.

           Note that the block_type data field in data blocks is either
           a number >=0, meaning a link to the next block, or LAST_BLOCK
           flag (-2) meaning the last block in the current message.  This
           works much like DOS' FAT.
        */
```

## read-delete-original-note

- **Source:** `src/mail.cpp` (`read_delete`, lines `386-389` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/* READ_DELETE */
/* read_delete takes 1 char pointer to the name of the person whose mail
you're retrieving.  It returns to you a char pointer to the message text.
The mail is then discarded from the file and the mail index. */
```
