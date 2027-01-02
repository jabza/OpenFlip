// Contacts often keep a number as it's dialled at home. The networks want it with
// the country's code, and the network that the phone is in says which that is.

/// The network's country, what is dialled before a number from there, and what
/// people put in front at home. From ITU-T E.212 and E.164.
const COUNTRIES: &[(u16, &str, &str)] = &[
    (202, "30", ""), (204, "31", "0"), (206, "32", "0"), (208, "33", "0"), (212, "377", ""), (213, "376", ""), (214, "34", ""), (216, "36", "06"),
    (218, "387", "0"), (219, "385", "0"), (220, "381", "0"), (221, "383", "0"), (222, "39", ""), (226, "40", "0"), (228, "41", "0"), (230, "420", ""),
    (231, "421", "0"), (232, "43", "0"), (234, "44", "0"), (235, "44", "0"), (238, "45", ""), (240, "46", "0"), (242, "47", ""), (244, "358", "0"),
    (246, "370", "0"), (247, "371", ""), (248, "372", ""), (250, "7", "8"), (255, "380", "0"), (257, "375", "80"), (259, "373", "0"), (260, "48", ""),
    (262, "49", "0"), (266, "350", ""), (268, "351", ""), (270, "352", ""), (272, "353", "0"), (274, "354", ""), (276, "355", "0"), (278, "356", ""),
    (280, "357", ""), (282, "995", "0"), (283, "374", "0"), (284, "359", "0"), (286, "90", "0"), (293, "386", "0"), (294, "389", "0"), (295, "423", ""),
    (297, "382", "0"), (302, "1", "1"), (310, "1", "1"), (311, "1", "1"), (312, "1", "1"), (313, "1", "1"), (316, "1", "1"), (334, "52", ""),
    (370, "1", "1"), (400, "994", "0"), (401, "7", "8"), (404, "91", "0"), (405, "91", "0"), (410, "92", "0"), (413, "94", "0"), (414, "95", "0"),
    (415, "961", "0"), (416, "962", "0"), (417, "963", "0"), (418, "964", "0"), (419, "965", ""), (420, "966", "0"), (421, "967", "0"), (422, "968", ""),
    (424, "971", "0"), (425, "972", "0"), (426, "973", ""), (427, "974", ""), (429, "977", "0"), (432, "98", "0"), (440, "81", "0"), (441, "81", "0"),
    (450, "82", "0"), (452, "84", "0"), (454, "852", ""), (455, "853", ""), (456, "855", "0"), (457, "856", "0"), (460, "86", "0"), (466, "886", "0"),
    (470, "880", "0"), (502, "60", "0"), (505, "61", "0"), (510, "62", "0"), (515, "63", "0"), (520, "66", "0"), (525, "65", ""), (528, "673", ""),
    (530, "64", "0"), (602, "20", "0"), (603, "213", "0"), (604, "212", "0"), (605, "216", ""), (606, "218", "0"), (608, "221", ""), (612, "225", ""),
    (620, "233", "0"), (621, "234", "0"), (624, "237", ""), (631, "244", ""), (634, "249", "0"), (635, "250", "0"), (636, "251", "0"), (639, "254", "0"),
    (640, "255", "0"), (641, "256", "0"), (643, "258", ""), (645, "260", "0"), (648, "263", "0"), (649, "264", "0"), (655, "27", "0"), (704, "502", ""),
    (706, "503", ""), (708, "504", ""), (710, "505", ""), (712, "506", ""), (714, "507", ""), (716, "51", "0"), (722, "54", "0"), (724, "55", "0"),
    (730, "56", ""), (732, "57", ""), (734, "58", "0"), (736, "591", "0"), (740, "593", "0"), (744, "595", "0"), (748, "598", "0"),
];

/// Digits with the country's code and nothing else, as the networks want them.
pub fn whole(written: &str, mcc: u16) -> Option<String> {
    let digits: String = written.chars().filter(char::is_ascii_digit).collect();
    let abroad = written.trim_start().starts_with('+');
    let full = if abroad {
        // Some write +44 (0)7700, where the nought isn't dialled.
        match COUNTRIES.iter().find(|c| !c.2.is_empty() && digits.strip_prefix(c.1).is_some_and(|r| r.starts_with(c.2)) && written.contains(&format!("({})", c.2))) {
            Some(c) => format!("{}{}", c.1, &digits[c.1.len() + c.2.len()..]),
            None => digits,
        }
    } else if let Some(rest) = digits.strip_prefix("00") {
        rest.to_string()
    } else {
        let &(_, code, home) = COUNTRIES.iter().find(|c| c.0 == mcc)?;
        if mcc == 310 || (311..=316).contains(&mcc) || mcc == 302 {
            match digits.strip_prefix("011") { Some(rest) => return good(rest.to_string()), None => if digits.len() == 11 && digits.starts_with('1') { digits } else { format!("1{digits}") } }
        } else if !home.is_empty() && digits.starts_with(home) {
            format!("{code}{}", &digits[home.len()..])
        } else {
            format!("{code}{digits}")
        }
    };
    good(full)
}

/// As somebody wrote it, without what is only for the eye
pub fn plain(written: &str) -> String {
    let digits: String = written.chars().filter(char::is_ascii_digit).collect();
    if written.trim_start().starts_with('+') { format!("+{digits}") } else { digits }
}

fn good(full: String) -> Option<String> {
    // Short ones are for services, and no number in the world is longer than 15.
    ((8..=15).contains(&full.len()) && !full.starts_with('0')).then_some(full)
}

#[cfg(test)]
mod tests {
    use super::whole;

    #[test]
    fn numbers_as_people_write_them() {
        for (written, mcc, want) in [
            ("07700 900123", 234, "447700900123"), ("+44 7700 900123", 262, "447700900123"), ("0044 7700 900123", 262, "447700900123"),
            ("+44 (0)7700 900123", 0, "447700900123"), ("0151 23456789", 262, "4915123456789"), ("612 345 678", 214, "34612345678"),
            ("(555) 010-0199", 310, "15550100199"), ("1 555 010 0199", 310, "15550100199"), ("011 44 7700 900123", 310, "447700900123"),
            ("347 123 4567", 222, "393471234567"), ("06 20 123 4567", 216, "36201234567"), ("8 912 345-67-89", 250, "79123456789"),
            ("+39 06 1234 5678", 222, "390612345678"),
        ] { assert_eq!(whole(written, mcc).as_deref(), Some(want), "{written}"); }
        for (written, mcc) in [("07700 900123", 0), ("999", 234), ("", 234), ("+12345678901234567", 234), ("hello", 234)] {
            assert_eq!(whole(written, mcc), None, "{written}");
        }
    }
}
