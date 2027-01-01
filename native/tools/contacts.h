// Contacts for the other phone Tools. Call these from key(). Both open the
// Contacts app, and Back returns to the caller.
#pragma once
void contacts_pick(void (*picked)(const char *number)); // Choose one number
void contacts_add(const char *number);                  // A new person with this number
