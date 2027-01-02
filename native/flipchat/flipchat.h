// What the FlipChat screens know. The service in native/flipchat/service does
// the talking and keeps the records.
//
// Reads answer at once from those records. Commands only ask. Their effect
// arrives later, with fc_update() returning true. link.c talks to the
// service and fake.c makes up some chats for the PC and the browser.
#pragma once

#include "phone/phone.h"
#include <stdbool.h>
#include <stdint.h>

enum {
    FC_NAME = PHONE_NAME, // Bytes including the terminator, as all of these
    FC_NUMBER = PHONE_NUMBER,
    FC_TEXT = 4096,       // Longer ones are cut when shown
    FC_START = 96,        // The start of a text in a list, a quote or a notice
    FC_EMOJI = 24,
    FC_HINT = 64
};

// --- The owner's accounts ---

// Each chat belongs to one of these. The screens treat them alike.
enum fc_net { FC_SIGNAL, FC_TELEGRAM, FC_NETS };

enum fc_link {
    FC_ABSENT,   // The service isn't running
    FC_OUT,
    FC_JOINING,
    FC_IN
};
enum fc_online { FC_OFFLINE, FC_CONNECTING, FC_ONLINE };
enum fc_trouble {
    FC_FINE,
    FC_ENDED,      // The account was signed out from elsewhere, or moved to another phone
    FC_BANNED,
    FC_OUTDATED,   // The network no longer talks to this version
    FC_WRONG,      // What the owner typed in the last step
    FC_TOO_OFTEN,  // It has to wait for a while
    FC_NO_CODE,    // Telegram has no way to get a code to this owner
    FC_NO_NETWORK,
    FC_NOT_BUILT   // This build has no key for the network
};
// What is needed from the owner next, while joining
enum fc_step {
    FC_BUSY,       // Nothing
    FC_HUMAN,      // The page at FC_PUZZLE, solved in the Browser. What it opens then is the answer
    FC_CODE,       // hint says where it went, if that's an address
    FC_LOCK_PIN,   // That guards a Signal number
    FC_PASSWORD,   // Of a Telegram account. hint may say what it is
    FC_EMAIL,      // An address for the codes
    FC_FIRST_NAME  // A new account
};
enum fc_way { FC_NO_WAY, FC_BY_TEXT, FC_BY_CALL, FC_BY_APP, FC_BY_EMAIL }; // How a code comes
#define FC_PUZZLE "https://signalcaptchas.org/registration/generate.html"
struct fc_account {
    enum fc_link link;
    enum fc_online online;
    enum fc_trouble trouble;
    enum fc_step step;
    enum fc_way way, other;  // How the code comes, and how another one could
    int digits;              // Of the code, or 0 if that isn't known
    int wait;                // Seconds until that other way is open
    char hint[FC_HINT];
    int loading;             // Percent of the older messages, or -1 when that is over
    char name[FC_NAME], number[FC_NUMBER]; // The owner's own
};
void fc_account(enum fc_net net, struct fc_account *out);
void fc_join(enum fc_net net, const char *number);
void fc_answer(enum fc_net net, enum fc_step step, const char *said);
void fc_other_way(enum fc_net net);      // Sends another code
void fc_join_stop(enum fc_net net);
void fc_sign_out(enum fc_net net);       // Forgets its chats on this phone too

// All of it together
struct fc_status {
    bool there;              // The service runs
    int accounts;            // How many are in use
    enum fc_online online;   // Of the one that is worst off
    int loading;             // As above
    bool full;               // The phone's storage is
    int64_t size;            // Bytes of pictures and sounds on this phone
};
void fc_status(struct fc_status *out);

// --- Chats ---

// What a message is. Its text is the caption, or the name of a file, place or person.
enum fc_type {
    FC_WORDS, FC_PHOTO, FC_VIDEO, FC_STICKER, FC_VOICE, FC_SOUND, FC_FILE, FC_PLACE, FC_PERSON, FC_POLL,
    FC_GIF,
    FC_CALL,    // seconds is 0 if nobody answered
    FC_NEWS,    // A line about the group, such as who joined
    FC_DELETED,
    FC_UNKNOWN
};
enum fc_state { FC_RECEIVED, FC_SENDING, FC_SENT, FC_DELIVERED, FC_READ, FC_FAILED };

struct fc_chat {
    int64_t id;
    enum fc_net net;
    char name[FC_NAME], number[FC_NUMBER]; // Number is empty for a group
    char last[FC_START], who[FC_NAME];     // The newest message, and in a group who wrote it
    enum fc_type type;
    enum fc_state state;
    int seconds;    // Of a call
    bool video;
    int64_t when;
    int unread;
    bool group, draft, archived, pinned, muted;
    bool closed;    // Only its admins may write, or it's over
    bool callable;
    bool mentioned; // Somebody called the owner by name
    char typing[FC_NAME]; // Who is writing just now, or empty
};
// Pinned first, then the newest. The filter holds keypad digits, as for contacts.
int fc_chat_count(bool archived, const char *filter);
bool fc_chats(bool archived, const char *filter, int i, struct fc_chat *out);
bool fc_chat(int64_t id, struct fc_chat *out);
int fc_unread(void);              // Chats with something new. Without muted and archived ones.
void fc_open(int64_t chat);       // It is in front: its messages are read. 0 when it's left.
void fc_typing(int64_t chat);     // With each key while writing
void fc_draft(int64_t chat, char out[FC_TEXT]);
void fc_draft_save(int64_t chat, const char *text);
enum fc_mark { FC_ARCHIVE, FC_PIN, FC_MUTE, FC_UNREAD, FC_BLOCK };
void fc_mark(int64_t chat, enum fc_mark mark, bool on);
void fc_clear(int64_t chat);      // Its messages, and the chat from the list
void fc_leave(int64_t chat);      // A group

// Someone to write to. Asks each network in use, and fc_found() then gives the chat
// with them in each, or 0 where they aren't. The number has its country code, or is one
// of the country that the phone is in.
enum fc_search { FC_IDLE, FC_ASKING, FC_FOUND, FC_NOT_THERE, FC_NO_ANSWER };
void fc_find(const char *number);
enum fc_search fc_found(int64_t chat[FC_NETS]);
// The chat with the same person in the other network, or 0
int64_t fc_twin(int64_t chat);

struct fc_member { int64_t id; char name[FC_NAME], number[FC_NUMBER]; bool admin, me; };
struct fc_info {
    char about[512];    // What the person or the group says about itself
    int members, vanish; // Seconds after which messages disappear, or 0
    bool blocked, admin;
    bool may_add, may_name; // What the owner may do with this group
    char safety[72];    // Signal: 60 digits that both phones show if nobody listens in
};
bool fc_info(int64_t chat, struct fc_info *out);
bool fc_members(int64_t chat, int i, struct fc_member *out);
void fc_vanish(int64_t chat, int seconds);
// Groups. A new one comes back from fc_found(), and people are numbers from Contacts.
void fc_group(enum fc_net net, const char *name, const char *const *numbers, int count);
void fc_group_name(int64_t chat, const char *name);
void fc_group_add(int64_t chat, const char *number);
void fc_group_remove(int64_t chat, int64_t member);

// --- Messages ---

enum fc_file { FC_NOT_HERE, FC_COMING, FC_HERE, FC_LOST };
struct fc_message {
    int64_t id, when;
    enum fc_type type;
    enum fc_state state;
    bool starred, edited, forwarded, heard;
    bool once;                // A picture or video that can be seen one time. Then it's FC_LOST
    bool video;               // Of a call
    char from[FC_NAME];       // Empty if it is the owner's own
    char text[FC_TEXT];
    char quote_from[FC_NAME], quote[FC_START]; // What it answers. Empty if nothing.
    enum fc_type quote_type;
    char reactions[FC_EMOJI]; // Each sign once
    int reacted;              // How many people did
    int seconds;              // Of a sound or video
    int64_t bytes;            // Of a file
    enum fc_file file;
    int width, height;        // Of its small picture, or 0
};
int fc_message_count(int64_t chat);
bool fc_message(int64_t chat, int back, struct fc_message *out); // 0 is the newest
int fc_message_back(int64_t chat, int64_t id);                   // Its place now, or -1

void fc_send(int64_t chat, const char *text, int64_t answers);   // 0 if it answers none
// A photo or video first goes to the service, which makes it smaller. Then it can be
// shown, as the message FC_PICK, and sent. It comes from a file or from the camera.
enum { FC_PICK = -1, FC_FINDER = -2 };                           // Instead of a message in fc_show()
enum fc_picked { FC_NOT_PICKED, FC_PICKING, FC_PICKED, FC_NO_PHOTO };
bool fc_pick(const char *path);
enum fc_picked fc_picked(bool *film);
void fc_send_picked(int64_t chat, const char *caption, int64_t answers);
// The camera. Its view is the message FC_FINDER.
struct fc_camera { bool there, failed, filming; int ms; };
void fc_camera(struct fc_camera *out);
void fc_camera_open(void);
void fc_camera_close(void);
void fc_camera_snap(void);                                       // Picks what it sees
void fc_camera_film(bool on);                                    // And what it saw since then
// Short films without sound. Looks for words, or for what is popular.
enum fc_search fc_gifs(int *count);
void fc_gifs_find(const char *words);
enum { FC_GIF_W = 108, FC_GIF_H = 81 };
bool fc_gif(int i, int64_t now, uint16_t rgb565[FC_GIF_W * FC_GIF_H]); // The picture for this moment
void fc_send_gif(int64_t chat, int i, int64_t answers);
void fc_send_place(int64_t chat, double latitude, double longitude);
void fc_send_person(int64_t chat, const char *name, const char *number);
void fc_retry(int64_t message);
void fc_edit(int64_t message, const char *text);
void fc_delete(int64_t message, bool everyone);
void fc_react(int64_t message, const char *emoji);               // "" takes it back
void fc_star(int64_t message, bool on);
void fc_forward(int64_t message, int64_t chat);
int fc_starred_count(void);
bool fc_starred(int i, int64_t *chat, struct fc_message *out);

struct fc_poll {
    bool many;  // More than one answer is allowed
    int count;
    struct { char text[FC_NAME]; int votes; bool mine; } option[12];
};
bool fc_poll(int64_t message, struct fc_poll *out);
void fc_vote(int64_t message, unsigned options); // One bit for each
bool fc_place(int64_t message, double *latitude, double *longitude);
bool fc_person(int64_t message, char name[FC_NAME], char number[FC_NUMBER]);

// --- Pictures and sounds ---

// The service reads the files that strangers send. The shell only gets pixels.
// FC_CLEAR is where a sticker lets the page through.
enum { FC_SMALL_W = 168, FC_SMALL_H = 126, FC_CLEAR = 0x0821 };
bool fc_small(int64_t message, uint16_t *rgb565, int room); // width x height of the message
unsigned fc_small_turn(void);         // Another number when one of them looks better now
void fc_fetch(int64_t message);       // Loads the file onto this phone
// The whole picture on the screen, or a part of it. At zoom 1 all of it fits,
// and x and y from 0 to 100 say which part is in the middle.
// Turned puts its top at the right edge of the screen. A video shows the moment that
// fc_audio() tells, and fc_play() starts it.
struct fc_view { int64_t message; int width, height, zoom, x, y; bool turned; };
void fc_show(const struct fc_view *view);                        // Message 0 when it's closed
const uint16_t *fc_shown(int *width, int *height);               // NULL while it's on its way
// A path to its file, for another Tool to read. It holds until the next one is asked for.
enum { FC_PATH = 256 };
bool fc_file(int64_t message, char path[FC_PATH]);

struct fc_audio {
    int64_t message;    // What plays, or 0
    bool paused, recording, recorded;
    int ms, length;
    int level;          // Of the microphone, 0 to 100
};
void fc_audio(struct fc_audio *out);
void fc_play(int64_t message);        // Again to pause and go on
void fc_play_from(int ms);            // Another moment of what plays
void fc_play_stop(void);
void fc_record(void);
void fc_record_stop(void);            // Keeps it, to listen to or to send
void fc_record_drop(void);
void fc_record_send(int64_t chat);

// --- Calls ---

// One at a time. An ended call stays for about two seconds to be read.
enum fc_call_state { FC_NO_CALL, FC_CALLING, FC_RINGS_THERE, FC_RINGS, FC_JOINS, FC_TALKS, FC_LOST_TOUCH, FC_OVER };
enum fc_call_end { FC_HUNG_UP, FC_WAS_BUSY, FC_DECLINED, FC_UNANSWERED, FC_NOT_ALLOWED, FC_CALL_FAILED };
struct fc_call {
    unsigned id;
    int64_t chat;
    enum fc_net net;
    enum fc_call_state state;
    enum fc_call_end end;
    bool video;               // It is, or was meant as, a video call
    bool camera, muted;       // The owner's own. The camera is off until fc_call_camera()
    bool their_camera, their_mute;
    enum phone_route route;
    int64_t since;            // Monotonic ms when it was answered, 0 before that
    char name[FC_NAME], number[FC_NUMBER];
};
bool fc_call(struct fc_call *out);
void fc_dial(int64_t chat, bool video);
void fc_pick_up(void);
void fc_hang_up(void);        // Also declines
void fc_mute(bool on);
void fc_speaker(bool on);
void fc_call_camera(bool on);
// The picture that comes, or the small one that goes. NULL if there is none just now.
enum { FC_OWN_W = 80, FC_OWN_H = 60 };
const uint16_t *fc_call_view(bool own, int *width, int *height);

// --- Choices, kept by the service ---

enum fc_choice {
    FC_STAY,      // 0 connected all the time, which keeps the phone awake, 1 looks every quarter of an hour, 2 only while open
    FC_RECEIPTS,  // Others see what the owner has read
    FC_LOAD,      // Pictures come by themselves: 0 always, 1 on Wi-Fi, 2 never
    FC_GROUPS,    // Groups make a sound
    FC_CHOICES
};
int fc_choice(enum fc_choice choice);
void fc_choose(enum fc_choice choice, int value);
void fc_tidy(void); // Deletes pictures and sounds from this phone. They can be loaded again.

// Something that deserves a sound and a notice. False when there is nothing new.
struct fc_event {
    enum { FC_ARRIVED, FC_NOT_SENT, FC_MISSED, FC_SIGNED_OUT } kind;
    int64_t chat;
    enum fc_net net;
    char name[FC_NAME], who[FC_NAME]; // The chat's, and in a group who wrote
    enum fc_type type;
    char text[FC_START];
};
bool fc_event(struct fc_event *out);

// The shell's side, as in phone.h.
struct pollfd;
void fc_start(void);
void fc_close(void);
void fc_front(bool shown, bool lit, bool wifi); // The tool is in front, a screen is on, and how the phone is online
// Whether the phone has to stay awake for it, and when to wake up for a look, in wall
// clock ms or 0. Nothing arrives while the phone sleeps.
bool fc_awake(int64_t *look_at);
bool fc_update(int64_t now);
int fc_wait(struct pollfd *peer, int timeout, int64_t now);
