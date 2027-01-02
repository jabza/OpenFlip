// What the screens of Messages know: texts, and the chats of Signal and Telegram.
//
// Texts are in the phone's own records, see phone/phone.h. The service in
// native/talk/service talks to the other two and keeps their chats. talk.c brings both
// together, link.c talks to the service, and fake.c makes up some chats for the PC and
// the browser.
//
// Reads answer at once from the records. Commands only ask. Their effect arrives later,
// with talk_update() or phone_update() returning true.
#pragma once

#include "phone/phone.h"
#include <stdbool.h>
#include <stdint.h>

enum {
    TALK_NAME = PHONE_NAME, // Bytes including the terminator, as all of these
    TALK_NUMBER = PHONE_NUMBER,
    TALK_TEXT = 4096,       // Longer ones are cut when shown
    TALK_START = 96,        // The start of a text in a list, a quote or a notice
    TALK_EMOJI = 24,
    TALK_HINT = 64
};

// --- The owner's accounts ---

// Each chat belongs to one of these. The screens treat them alike, as far as each can do
// the same. Texts need no account.
enum talk_net { TALK_SIGNAL, TALK_TELEGRAM, TALK_NETS, TALK_SMS = TALK_NETS, TALK_WAYS };

enum talk_link {
    TALK_ABSENT,   // The service isn't running
    TALK_OUT,
    TALK_JOINING,
    TALK_IN
};
enum talk_online { TALK_OFFLINE, TALK_CONNECTING, TALK_ONLINE };
enum talk_trouble {
    TALK_FINE,
    TALK_ENDED,      // The account was signed out from elsewhere, or moved to another phone
    TALK_BANNED,
    TALK_OUTDATED,   // The network no longer talks to this version
    TALK_WRONG,      // What the owner typed in the last step
    TALK_TOO_OFTEN,  // It has to wait for a while
    TALK_NO_CODE,    // Telegram has no way to get a code to this owner
    TALK_NO_NETWORK,
    TALK_NOT_BUILT   // This build has no key for the network
};
// What is needed from the owner next, while joining
enum talk_step {
    TALK_BUSY,       // Nothing
    TALK_HUMAN,      // The page at TALK_PUZZLE, solved in the Browser. What it opens then is the answer.
                     // In an account that's in use, messages to somebody new wait for it, and it's at TALK_PUZZLE_AGAIN.
    TALK_CODE,       // hint says where it went, if that's an address
    TALK_LOCK_PIN,   // That guards a Signal number
    TALK_PASSWORD,   // Of a Telegram account. hint may say what it is
    TALK_EMAIL,      // An address for the codes
    TALK_FIRST_NAME  // A new account
};
enum talk_way { TALK_NO_WAY, TALK_BY_TEXT, TALK_BY_CALL, TALK_BY_APP, TALK_BY_EMAIL }; // How a code comes
#define TALK_PUZZLE "https://signalcaptchas.org/registration/generate.html"
#define TALK_PUZZLE_AGAIN "https://signalcaptchas.org/challenge/generate.html"
struct talk_account {
    enum talk_link link;
    enum talk_online online;
    enum talk_trouble trouble;
    enum talk_step step;
    enum talk_way way, other;  // How the code comes, and how another one could
    int digits;              // Of the code, or 0 if that isn't known
    int wait;                // Seconds until that other way is open
    char hint[TALK_HINT];
    int loading;             // Percent of the older messages, or -1 when that is over
    char name[TALK_NAME], number[TALK_NUMBER]; // The owner's own
};
void talk_account(enum talk_net net, struct talk_account *out);
void talk_join(enum talk_net net, const char *number);
void talk_answer(enum talk_net net, enum talk_step step, const char *said);
void talk_other_way(enum talk_net net);      // Sends another code
void talk_join_stop(enum talk_net net);
void talk_sign_out(enum talk_net net);       // Forgets its chats on this phone too

// All of it together
struct talk_status {
    bool there;              // The service runs
    int accounts;            // How many are in use
    enum talk_online online;   // Of the one that is worst off
    int loading;             // As above
    bool full;               // The phone's storage is
    int64_t size;            // Bytes of pictures and sounds on this phone
};
void talk_status(struct talk_status *out);

// --- Chats ---

// What a message is. Its text is the caption, or the name of a file, place or person.
enum talk_type {
    TALK_WORDS, TALK_PHOTO, TALK_VIDEO, TALK_STICKER, TALK_VOICE, TALK_SOUND, TALK_FILE, TALK_PLACE, TALK_PERSON, TALK_POLL,
    TALK_GIF,
    TALK_CALL,    // seconds is 0 if nobody answered, and heard says that the owner declined it
    TALK_NEWS,    // A line about the group, such as who joined
    TALK_DELETED,
    TALK_UNKNOWN
};
enum talk_state { TALK_RECEIVED, TALK_SENDING, TALK_SENT, TALK_DELIVERED, TALK_READ, TALK_FAILED };

struct talk_chat {
    int64_t id;
    enum talk_net net;
    char name[TALK_NAME], number[TALK_NUMBER]; // Number is empty for a group
    char last[TALK_START], who[TALK_NAME];     // The newest message, and in a group who wrote it
    enum talk_type type;
    enum talk_state state;
    int seconds;    // Of a call
    bool video;
    int64_t when;
    int unread;
    bool group, draft, archived, pinned, muted;
    bool closed;    // Only its admins may write, or it's over
    bool callable;
    bool mentioned; // Somebody called the owner by name
    char typing[TALK_NAME]; // Who is writing just now, or empty
};
// Pinned first, then the newest. The filter holds keypad digits, as for contacts.
int talk_chat_count(bool archived, const char *filter);
bool talk_chats(bool archived, const char *filter, int i, struct talk_chat *out);
bool talk_chat(int64_t id, struct talk_chat *out);
int talk_unread(void);              // Chats with something new. Without muted and archived ones.
void talk_open(int64_t chat);       // It is in front: its messages are read. 0 when it's left.
void talk_typing(int64_t chat);     // With each key while writing
void talk_draft(int64_t chat, char out[TALK_TEXT]);
void talk_draft_save(int64_t chat, const char *text);
enum talk_mark { TALK_ARCHIVE, TALK_PIN, TALK_MUTE, TALK_UNREAD, TALK_BLOCK };
void talk_mark(int64_t chat, enum talk_mark mark, bool on);
void talk_clear(int64_t chat);      // Its messages, and the chat from the list
void talk_leave(int64_t chat);      // A group

// Someone to write to. Asks each network in use, and talk_found() then gives the chat
// with them in each, or 0 where they aren't. The one by text is there at once, if the
// number can have texts. The number has its country code, or is one of the country that
// the phone is in. The last two answers are about the networks alone.
enum talk_search { TALK_IDLE, TALK_ASKING, TALK_FOUND, TALK_NOT_THERE, TALK_NO_ANSWER };
void talk_find(const char *number);
enum talk_search talk_found(int64_t chat[TALK_WAYS]);
int64_t talk_latest(const char *number);     // The chat with them that was used last, or 0
int64_t talk_caller(const char *number, enum talk_net net); // The one over this network, if it can call them, or 0
int64_t talk_text_chat(const char *number);  // Also with a sender who has no number, such as "INFO"
// A name for a chat that stays the same after a restart, for app_show() and notices
enum { TALK_KEY = TALK_NUMBER + 1 };
void talk_key(int64_t chat, char *out, int size);
int64_t talk_by_key(const char *key);        // 0 if it's none

struct talk_member { int64_t id; char name[TALK_NAME], number[TALK_NUMBER]; bool admin, me; };
struct talk_info {
    char about[512];    // What the person or the group says about itself
    int members, vanish; // Seconds after which messages disappear, or 0
    bool blocked, admin;
    bool may_add, may_name; // What the owner may do with this group
    char safety[72];    // Signal: 60 digits that both phones show if nobody listens in
};
bool talk_info(int64_t chat, struct talk_info *out);
bool talk_members(int64_t chat, int i, struct talk_member *out);
void talk_vanish(int64_t chat, int seconds);
// Groups. A new one comes back from talk_found(), and people are numbers from Contacts.
void talk_group(enum talk_net net, const char *name, const char *const *numbers, int count);
void talk_group_name(int64_t chat, const char *name);
void talk_group_add(int64_t chat, const char *number);
void talk_group_remove(int64_t chat, int64_t member);

// --- Messages ---

enum talk_file { TALK_NOT_HERE, TALK_COMING, TALK_HERE, TALK_LOST };
struct talk_message {
    int64_t id, when;
    enum talk_type type;
    enum talk_state state;
    bool starred, edited, forwarded, heard;
    bool once;                // A picture or video that can be seen one time. Then it's TALK_LOST
    bool video;               // Of a call
    char from[TALK_NAME];       // Empty if it is the owner's own
    char text[TALK_TEXT];
    char quote_from[TALK_NAME], quote[TALK_START]; // What it answers. Empty if nothing.
    enum talk_type quote_type;
    char reactions[TALK_EMOJI]; // Each sign once
    int reacted;              // How many people did
    int seconds;              // Of a sound or video
    int64_t bytes;            // Of a file
    enum talk_file file;
    int width, height;        // Of its small picture, or 0
};
int talk_message_count(int64_t chat);
bool talk_message(int64_t chat, int back, struct talk_message *out); // 0 is the newest
int talk_message_back(int64_t chat, int64_t id);                   // Its place now, or -1

// 0 if it answers none. False if it can't leave at all, as a text without a SIM. Then
// nothing was sent, and the draft stays.
bool talk_send(int64_t chat, const char *text, int64_t answers);
// A photo or video first goes to the service, which makes it smaller. Then it can be
// shown, as the message TALK_PICK, and sent. It comes from a file or from the camera.
enum { TALK_PICK = -1, TALK_FINDER = -2 };                           // Instead of a message in talk_show()
enum talk_picked { TALK_NOT_PICKED, TALK_PICKING, TALK_PICKED, TALK_NO_PHOTO };
bool talk_pick(const char *path);
enum talk_picked talk_picked(bool *film);
void talk_send_picked(int64_t chat, const char *caption, int64_t answers);
// The camera. Its view is the message TALK_FINDER.
struct talk_camera { bool there, failed, filming; int ms; };
void talk_camera(struct talk_camera *out);
void talk_camera_open(void);
void talk_camera_close(void);
void talk_camera_snap(void);                                       // Picks what it sees
void talk_camera_film(bool on);                                    // And what it saw since then
// Short films without sound. Looks for words, or for what is popular.
enum talk_search talk_gifs(int *count);
void talk_gifs_find(const char *words);
enum { TALK_GIF_W = 108, TALK_GIF_H = 81 };
bool talk_gif(int i, int64_t now, uint16_t rgb565[TALK_GIF_W * TALK_GIF_H]); // The picture for this moment
void talk_send_gif(int64_t chat, int i, int64_t answers);
bool talk_send_place(int64_t chat, double latitude, double longitude);
bool talk_send_person(int64_t chat, const char *name, const char *number);
void talk_retry(int64_t message);
void talk_edit(int64_t message, const char *text);
void talk_delete(int64_t message, bool everyone);
void talk_react(int64_t message, const char *emoji);               // "" takes it back
void talk_star(int64_t message, int64_t chat, bool on);          // In this chat
// Only words, places and people fit into a text.
bool talk_can_forward(const struct talk_message *message, int64_t chat);
bool talk_forward(const struct talk_message *message, int64_t chat);
// Calls of the past over the networks, the newest first. Those of the phone are in phone.h.
int talk_past_calls(void);
bool talk_past_call(int i, int64_t *chat, struct talk_message *out);
int talk_starred_count(void);
bool talk_starred(int i, int64_t *chat, struct talk_message *out);

struct talk_poll {
    bool many;  // More than one answer is allowed
    int count;
    struct { char text[TALK_NAME]; int votes; bool mine; } option[12];
};
bool talk_poll(int64_t message, struct talk_poll *out);
void talk_vote(int64_t message, unsigned options); // One bit for each
bool talk_place(int64_t message, double *latitude, double *longitude);
bool talk_person(int64_t message, char name[TALK_NAME], char number[TALK_NUMBER]);

// --- Pictures and sounds ---

// The service reads the files that strangers send. The shell only gets pixels.
// TALK_CLEAR is where a sticker lets the page through.
enum { TALK_SMALL_W = 168, TALK_SMALL_H = 126, TALK_CLEAR = 0x0821 };
bool talk_small(int64_t message, uint16_t *rgb565, int room); // width x height of the message
unsigned talk_small_turn(void);         // Another number when one of them looks better now
void talk_fetch(int64_t message);       // Loads the file onto this phone
// The whole picture on the screen, or a part of it. At zoom 1 all of it fits,
// and x and y from 0 to 100 say which part is in the middle.
// Turned puts its top at the right edge of the screen. A video shows the moment that
// talk_audio() tells, and talk_play() starts it.
struct talk_view { int64_t message; int width, height, zoom, x, y; bool turned; };
void talk_show(const struct talk_view *view);                        // Message 0 when it's closed
const uint16_t *talk_shown(int *width, int *height);               // NULL while it's on its way
// A path to its file, for another Tool to read. It holds until the next one is asked for.
enum { TALK_PATH = 256 };
bool talk_file(int64_t message, char path[TALK_PATH]);

struct talk_audio {
    int64_t message;    // What plays, or 0
    bool paused, recording, recorded;
    int ms, length;
    int level;          // Of the microphone, 0 to 100
};
void talk_audio(struct talk_audio *out);
void talk_play(int64_t message);        // Again to pause and go on
void talk_play_from(int ms);            // Another moment of what plays
void talk_play_stop(void);
void talk_record(void);
void talk_record_stop(void);            // Keeps it, to listen to or to send
void talk_record_drop(void);
void talk_record_send(int64_t chat);

// --- Calls ---

// One at a time. An ended call stays for about two seconds to be read.
enum talk_call_state { TALK_NO_CALL, TALK_CALLING, TALK_RINGS_THERE, TALK_RINGS, TALK_JOINS, TALK_TALKS, TALK_LOST_TOUCH, TALK_OVER };
enum talk_call_end { TALK_HUNG_UP, TALK_WAS_BUSY, TALK_DECLINED, TALK_UNANSWERED, TALK_NOT_ALLOWED, TALK_CALL_FAILED };
struct talk_call {
    unsigned id;
    int64_t chat;
    enum talk_net net;
    enum talk_call_state state;
    enum talk_call_end end;
    bool video;               // It is, or was meant as, a video call
    bool camera, muted;       // The owner's own. The camera is off until talk_call_camera()
    bool their_camera, their_mute;
    enum phone_route route;
    int64_t since;            // Monotonic ms when it was answered, 0 before that
    char name[TALK_NAME], number[TALK_NUMBER];
};
bool talk_call(struct talk_call *out);
void talk_dial(int64_t chat, bool video);
void talk_pick_up(void);
void talk_hang_up(void);        // Also declines
void talk_mute(bool on);
void talk_speaker(bool on);
void talk_call_camera(bool on);
// The picture that comes, or the small one that goes. NULL if there is none just now.
enum { TALK_OWN_W = 80, TALK_OWN_H = 60 };
const uint16_t *talk_call_view(bool own, int *width, int *height);

// --- Choices, kept by the service ---

enum talk_choice {
    TALK_STAY,      // 0 connected all the time, also while the phone sleeps, 1 looks every quarter of an hour, 2 only while open
    TALK_RECEIPTS,  // Others see what the owner has read
    TALK_LOAD,      // Pictures come by themselves: 0 always, 1 on Wi-Fi, 2 never
    TALK_GROUPS,    // Groups make a sound
    TALK_CHOICES
};
int talk_choice(enum talk_choice choice);
void talk_choose(enum talk_choice choice, int value);
void talk_tidy(void); // Deletes pictures and sounds from this phone. They can be loaded again.

// Something that deserves a sound and a notice. False when there is nothing new.
struct talk_event {
    enum { TALK_ARRIVED, TALK_NOT_SENT, TALK_MISSED, TALK_SIGNED_OUT, TALK_ASKS } kind; // The last one: TALK_HUMAN is the step
    int64_t chat;
    enum talk_net net;
    char name[TALK_NAME], who[TALK_NAME]; // The chat's, and in a group who wrote
    enum talk_type type;
    char text[TALK_START];
};
bool talk_event(struct talk_event *out);

// The shell's side, as in phone.h.
struct pollfd;
void talk_start(void);
void talk_close(void);
void talk_front(bool shown, bool lit, bool wifi); // The tool is in front, a screen is on, and how the phone is online
// Whether the phone has to stay awake for it, and when to wake up for a look, in wall
// clock ms or 0.
bool talk_awake(int64_t *look_at);
bool talk_update(int64_t now);
int talk_wait(struct pollfd *peer, int timeout, int64_t now);
