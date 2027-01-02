// What the WhatsApp screens know. The service in native/whatsapp/service does
// the talking and keeps the records.
//
// Reads answer at once from those records. Commands only ask. Their effect
// arrives later, with wa_update() returning true. link.c talks to the
// service and fake.c makes up some chats for the PC and the browser.
#pragma once

#include "phone/phone.h"
#include <stdbool.h>
#include <stdint.h>

enum {
    WA_NAME = PHONE_NAME, // Bytes including the terminator, as all of these
    WA_NUMBER = PHONE_NUMBER,
    WA_TEXT = 4096,       // Longer ones are cut when shown
    WA_START = 96,        // The start of a text in a list, a quote or a notice
    WA_EMOJI = 24,
    WA_CODE = 400
};

// --- The link to the owner's other phone ---

enum wa_link {
    WA_ABSENT,   // The service isn't running
    WA_UNLINKED,
    WA_LINKING,  // A code is on its way or waits for the other phone
    WA_LINKED
};
enum wa_online { WA_OFFLINE, WA_CONNECTING, WA_ONLINE };
enum wa_trouble {
    WA_FINE,
    WA_LOGGED_OUT, // The other phone took this one off its list
    WA_BANNED,
    WA_PASSKEY,    // The account wants a passkey, which this phone doesn't have
    WA_OUTDATED,   // WhatsApp no longer talks to this version
    WA_NO_LINK,    // The other phone said no, or nobody took the code in time
    WA_NO_ROOM     // The phone's storage is full
};
struct wa_status {
    enum wa_link link;
    enum wa_online online;
    enum wa_trouble trouble;
    char code[WA_CODE]; // For a QR code while linking, or empty
    char typed[12];     // Or eight letters to type on the other phone
    int loading;        // Percent of the older messages, or -1 when that is over
    char name[WA_NAME], number[WA_NUMBER]; // The owner's own
    int64_t size;       // Bytes of pictures and sounds on this phone
};
void wa_status(struct wa_status *out);
void wa_link(const char *number); // NULL asks for a QR code, a number for letters to type
void wa_link_stop(void);
void wa_unlink(void);             // Forgets everything on this phone too

// --- Chats ---

// What a message is. Its text is the caption, or the name of a file, place or person.
enum wa_type {
    WA_WORDS, WA_PHOTO, WA_VIDEO, WA_STICKER, WA_VOICE, WA_SOUND, WA_FILE, WA_PLACE, WA_PERSON, WA_POLL,
    WA_CALL,    // One that came while nobody could answer
    WA_NEWS,    // A line about the group, such as who joined
    WA_DELETED,
    WA_ONCE,    // May be seen once, and only on the other phone
    WA_UNKNOWN
};
enum wa_state { WA_RECEIVED, WA_SENDING, WA_SENT, WA_DELIVERED, WA_READ, WA_FAILED };

struct wa_chat {
    int64_t id;
    char name[WA_NAME], number[WA_NUMBER]; // Number is empty for a group
    char last[WA_START], who[WA_NAME];     // The newest message, and in a group who wrote it
    enum wa_type type;
    enum wa_state state;
    int64_t when;
    int unread;
    bool group, draft, archived, pinned, muted;
    bool closed;    // Only its admins may write
    bool mentioned; // Somebody called the owner by name
    char typing[WA_NAME]; // Who is writing just now, or empty
};
// Pinned first, then the newest. The filter holds keypad digits, as for contacts.
int wa_chat_count(bool archived, const char *filter);
bool wa_chats(bool archived, const char *filter, int i, struct wa_chat *out);
bool wa_chat(int64_t id, struct wa_chat *out);
int wa_unread(void);              // Chats with something new. Without muted and archived ones.
void wa_open(int64_t chat);       // It is in front: its messages are read. 0 when it's left.
void wa_typing(int64_t chat);     // With each key while writing
void wa_draft(int64_t chat, char out[WA_TEXT]);
void wa_draft_save(int64_t chat, const char *text);
enum wa_mark { WA_ARCHIVE, WA_PIN, WA_MUTE, WA_UNREAD, WA_BLOCK };
void wa_mark(int64_t chat, enum wa_mark mark, bool on);
void wa_clear(int64_t chat);      // Its messages, on this phone and the other one
void wa_leave(int64_t chat);      // A group

// Someone to write to. When WhatsApp knows the number, wa_found() gives the chat once.
// The number has its country code, or is one of the country that the phone is in.
enum wa_search { WA_IDLE, WA_ASKING, WA_FOUND, WA_NOT_THERE, WA_NO_ANSWER };
void wa_find(const char *number);
enum wa_search wa_found(int64_t *chat);

struct wa_member { char name[WA_NAME], number[WA_NUMBER]; bool admin, me; };
struct wa_info {
    char about[512];    // What the person or the group says about itself
    int members, vanish; // Seconds after which messages disappear, or 0
    bool blocked, admin;
};
bool wa_info(int64_t chat, struct wa_info *out);
bool wa_members(int64_t chat, int i, struct wa_member *out);
void wa_vanish(int64_t chat, int seconds);

// --- Messages ---

enum wa_file { WA_NOT_HERE, WA_COMING, WA_HERE, WA_LOST };
struct wa_message {
    int64_t id, when;
    enum wa_type type;
    enum wa_state state;
    bool starred, edited, forwarded, heard;
    char from[WA_NAME];       // Empty if it is the owner's own
    char text[WA_TEXT];
    char quote_from[WA_NAME], quote[WA_START]; // What it answers. Empty if nothing.
    enum wa_type quote_type;
    char reactions[WA_EMOJI]; // Each sign once
    int reacted;              // How many people did
    int seconds;              // Of a sound or video
    int64_t bytes;            // Of a file
    enum wa_file file;
    int width, height;        // Of its small picture, or 0
};
int wa_message_count(int64_t chat);
bool wa_message(int64_t chat, int back, struct wa_message *out); // 0 is the newest
int wa_message_back(int64_t chat, int64_t id);                   // Its place now, or -1

void wa_send(int64_t chat, const char *text, int64_t answers);   // 0 if it answers none
// A photo first goes to the service, which makes it smaller. Then it can be shown,
// as the message WA_PICK, and sent.
enum { WA_PICK = -1 };
enum wa_picked { WA_NOT_PICKED, WA_PICKING, WA_PICKED, WA_NO_PHOTO };
bool wa_pick(const char *path);
enum wa_picked wa_picked(void);
void wa_send_photo(int64_t chat, const char *caption);
void wa_send_place(int64_t chat, double latitude, double longitude);
void wa_send_person(int64_t chat, const char *name, const char *number);
void wa_retry(int64_t message);
void wa_edit(int64_t message, const char *text);
void wa_delete(int64_t message, bool everyone);
void wa_react(int64_t message, const char *emoji);               // "" takes it back
void wa_star(int64_t message, bool on);
void wa_forward(int64_t message, int64_t chat);
int wa_starred_count(void);
bool wa_starred(int i, int64_t *chat, struct wa_message *out);

struct wa_poll {
    bool many;  // More than one answer is allowed
    int count;
    struct { char text[WA_NAME]; int votes; bool mine; } option[12];
};
bool wa_poll(int64_t message, struct wa_poll *out);
void wa_vote(int64_t message, unsigned options); // One bit for each
bool wa_place(int64_t message, double *latitude, double *longitude);
bool wa_person(int64_t message, char name[WA_NAME], char number[WA_NUMBER]);

// --- Pictures and sounds ---

// The service reads the files that strangers send. The shell only gets pixels.
// WA_CLEAR is where a sticker lets the page through.
enum { WA_SMALL_W = 168, WA_SMALL_H = 126, WA_CLEAR = 0x0821 };
bool wa_small(int64_t message, uint16_t *rgb565, int room); // width x height of the message
unsigned wa_small_turn(void);         // Another number when one of them looks better now
void wa_fetch(int64_t message);       // Loads the file onto this phone
// The whole picture on the screen, or a part of it. At zoom 1 all of it fits,
// and x and y from 0 to 100 say which part is in the middle.
// Turned puts its top at the right edge of the screen. A video shows the moment that
// wa_audio() tells, and wa_play() starts it.
struct wa_view { int64_t message; int width, height, zoom, x, y; bool turned; };
void wa_show(const struct wa_view *view);                        // Message 0 when it's closed
const uint16_t *wa_shown(int *width, int *height);               // NULL while it's on its way
// A path to its file, for another Tool to read. It holds until the next one is asked for.
enum { WA_PATH = 256 };
bool wa_file(int64_t message, char path[WA_PATH]);

struct wa_audio {
    int64_t message;    // What plays, or 0
    bool paused, recording, recorded;
    int ms, length;
    int level;          // Of the microphone, 0 to 100
};
void wa_audio(struct wa_audio *out);
void wa_play(int64_t message);        // Again to pause and go on
void wa_play_from(int ms);            // Another moment of what plays
void wa_play_stop(void);
void wa_record(void);
void wa_record_stop(void);            // Keeps it, to listen to or to send
void wa_record_drop(void);
void wa_record_send(int64_t chat);

// --- Choices, kept by the service ---

enum wa_choice {
    WA_STAY,      // 0 connected all the time, which keeps the phone awake, 1 looks every quarter of an hour, 2 only while open
    WA_RECEIPTS,  // Others see what the owner has read
    WA_LOAD,      // Pictures come by themselves: 0 always, 1 on Wi-Fi, 2 never
    WA_GROUPS,    // Groups make a sound
    WA_CHOICES
};
int wa_choice(enum wa_choice choice);
void wa_choose(enum wa_choice choice, int value);
void wa_tidy(void); // Deletes pictures and sounds from this phone. They can be loaded again.

// Something that deserves a sound and a notice. False when there is nothing new.
struct wa_event {
    enum { WA_ARRIVED, WA_NOT_SENT, WA_RINGS, WA_MISSED, WA_LINK_LOST } kind;
    int64_t chat;
    char name[WA_NAME], who[WA_NAME]; // The chat's, and in a group who wrote
    enum wa_type type;
    char text[WA_START];
};
bool wa_event(struct wa_event *out);

// The shell's side, as in phone.h.
struct pollfd;
void wa_start(void);
void wa_close(void);
void wa_front(bool shown, bool lit, bool wifi); // The tool is in front, a screen is on, and how the phone is online
// Whether the phone has to stay awake for it, and when to wake up for a look, in wall
// clock ms or 0. Nothing arrives while the phone sleeps.
bool wa_awake(int64_t *look_at);
bool wa_update(int64_t now);
int wa_wait(struct pollfd *peer, int timeout, int64_t now);
