// Shared with the native manifest generator. Keep the array strict JSON.
// The opening assignment and the line containing only ]; delimit the data.
// IDs are stable across renames. Origins are complete HTTPS origins, no wildcards.
const OPENFLIP_WEB_TOOLS = [
  {
    "id": "whatsapp",
    "name": "WhatsApp",
    "icon": "chat",
    "display": "standalone",
    "url": "https://web.whatsapp.com/",
    "origins": ["https://web.whatsapp.com"],
    "keypad": { "navigation": "focus" }
  },
  {
    "id": "wikipedia",
    "name": "Wikipedia",
    "icon": "book",
    "display": "standalone",
    "url": "https://www.wikipedia.org/",
    "origins": ["https://www.wikipedia.org", "https://en.wikipedia.org"],
    "keypad": { "navigation": "focus", "search": "right" },
    "search": {
      "label": "Search articles",
      "url": "https://en.wikipedia.org/w/index.php",
      "parameter": "search"
    }
  },
  {
    "id": "uber",
    "name": "Uber",
    "icon": "car",
    "display": "standalone",
    "url": "https://m.uber.com/",
    "origins": ["https://m.uber.com", "https://auth.uber.com"],
    "keypad": { "navigation": "focus" }
  }
];

// The native generator also reads this strict JSON object. Each bitmap is
// 21 x 14 at 3x or 42 x 42 at 1x. A space is transparent and # uses the theme accent.
const OPENFLIP_WEB_ICONS = {
  "chat": [
    "                                          ",
    "                ###########               ",
    "             ################             ",
    "           ####################           ",
    "         ########         #######         ",
    "        ######              ######        ",
    "       #####                  #####       ",
    "      #####                    #####      ",
    "     #####                       ####     ",
    "     ####                         ####    ",
    "    ####    ####                  ####    ",
    "   ####    ######                  ####   ",
    "   ###    #######                   ###   ",
    "   ###    ########                  ####  ",
    "  ####    ########                   ###  ",
    "  ###     ########                   ###  ",
    "  ###     #######                    #### ",
    " ####      #####                      ### ",
    " ####      #####                      ### ",
    " ###        #####                     ### ",
    " ###        ######                    ### ",
    " ###         ######                   ### ",
    " ####         ######    ##            ### ",
    " ####          ####### #####          ### ",
    "  ###           ##############       #### ",
    "  ###            ###############     ###  ",
    "  ###              #############     ###  ",
    "  ####              ############    ####  ",
    "   ###                ##########    ###   ",
    "   ####                 #######    ####   ",
    "    ####                  ####     ###    ",
    "    ###                           ####    ",
    "    ###                          ####     ",
    "    ###                         ####      ",
    "    ###    #                  #####       ",
    "   ###  ######               #####        ",
    "   #############          #######         ",
    "   #############################          ",
    "   #######  ##################            ",
    "  #####        ############               ",
    "  ##                                      ",
    "                                          "
  ],
  "book": [
    "  #####       #####  ",
    "  #    ##   ##    #  ",
    "###      ###      ###",
    "# #       #       # #",
    "# # ####  #  #### # #",
    "# #       #       # #",
    "# # ####  #  #### # #",
    "# #       #       # #",
    "# # ###   #  ###  # #",
    "# #       #       # #",
    "# #####   #   ##### #",
    "#      ## # ##      #",
    "######## ### ########",
    "        #####        "
  ],
  "car": [
    "      #########      ",
    "     #         #     ",
    "    #           #    ",
    "   #             #   ",
    "####             ####",
    "  #################  ",
    " #                 # ",
    "#  ###         ###  #",
    "#  ###  #####  ###  #",
    "#       #####       #",
    "#                   #",
    " ################### ",
    "  ###           ###  ",
    "  ###           ###  "
  ],
  "globe": [
    "        #####        ",
    "      ## # # ##      ",
    "     #  #   #  #     ",
    "    #   #   #   #    ",
    "    #############    ",
    "   #   #     #   #   ",
    "   #   #     #   #   ",
    "   #   #     #   #   ",
    "   #   #     #   #   ",
    "    #############    ",
    "    #   #   #   #    ",
    "     #  #   #  #     ",
    "      ## # # ##      ",
    "        #####        "
  ]
};

const OpenFlipWebTools = (() => {
  const icons = Object.freeze(OPENFLIP_WEB_ICONS);
  for (const rows of Object.values(icons)) Object.freeze(rows);
  function origin(target) {
    try {
      const url = new URL(target);
      return url.protocol === 'https:' && !url.username && !url.password &&
        !url.hostname.includes('*') && url.href === target ? url.origin : null;
    } catch { return null; }
  }
  function allows(tool, target) {
    const host = origin(target);
    return host !== null && tool.origins.includes(host);
  }

  function register(entries) {
    const ids = new Set(['offline', 'browser']), names = new Set(['Browser']);
    return Object.freeze(entries.map(tool => {
      const { id, name, icon, display, origins, keypad, search } = tool;
      if (typeof id !== 'string' || !/^[a-z][a-z0-9-]*$/.test(id) || ids.has(id) ||
          !name || name !== name.trim() || names.has(name) ||
          !Object.hasOwn(icons, icon) || display !== 'standalone' || keypad?.navigation !== 'focus' ||
          !Array.isArray(origins) || !origins.every(o => o && origin(o + '/') === o) ||
          !allows(tool, tool.url) ||
          (search ? !search.label || !search.parameter || !allows(tool, search.url) ||
            !['down','up','left','right'].includes(keypad.search) : keypad.search))
        throw new Error('Invalid OpenFlip web tool: ' + id);
      ids.add(id);
      names.add(name);
      Object.freeze(origins);
      Object.freeze(keypad);
      if (search) Object.freeze(search);
      return Object.freeze(tool);
    }));
  }
  return { tools: register(OPENFLIP_WEB_TOOLS), icons, register, allows };
})();
if (typeof module !== 'undefined') module.exports = OpenFlipWebTools;
