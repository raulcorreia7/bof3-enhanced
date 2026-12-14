const BUTTONS: [(&str, u16); 16] = [
    ("select", 0x0001),
    ("l3", 0x0002),
    ("r3", 0x0004),
    ("start", 0x0008),
    ("up", 0x0010),
    ("right", 0x0020),
    ("down", 0x0040),
    ("left", 0x0080),
    ("l2", 0x0100),
    ("r2", 0x0200),
    ("l1", 0x0400),
    ("r1", 0x0800),
    ("triangle", 0x1000),
    ("circle", 0x2000),
    ("cross", 0x4000),
    ("square", 0x8000),
];

pub fn parse_press(text: &str) -> Result<(u16, u64, u64), String> {
    let (mask, span) = text
        .split_once('@')
        .ok_or_else(|| format!("bad press: {text}"))?;
    let (from, until) = span
        .split_once('-')
        .ok_or_else(|| format!("bad press: {text}"))?;
    let mask = u16::from_str_radix(mask, 16).map_err(|error| format!("bad mask: {error}"))?;
    let from = from
        .parse::<u64>()
        .map_err(|error| format!("bad start frame: {error}"))?;
    let until = until
        .parse::<u64>()
        .map_err(|error| format!("bad end frame: {error}"))?;
    if until < from {
        return Err(format!("press ends before it starts: {text}"));
    }
    Ok((mask, from, until))
}

pub fn parse_route_input(text: &str) -> Result<Vec<(u16, u64, u64)>, String> {
    let mut presses = Vec::new();
    for (line_no, raw) in text.lines().enumerate() {
        let line = raw.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        let words: Vec<&str> = line.split_whitespace().collect();
        let ["at", from, "hold", buttons @ .., "for", length] = words.as_slice() else {
            return Err(format!(
                "line {}: expected absolute `at N hold BUTTONS for N` route input",
                line_no + 1
            ));
        };
        if buttons.is_empty() {
            return Err(format!(
                "line {}: route input must name a button",
                line_no + 1
            ));
        }
        let mut mask = 0;
        for name in buttons.iter().copied() {
            let Some((_, bit)) = BUTTONS.iter().find(|(button, _)| *button == name) else {
                return Err(format!("line {}: unknown button {name}", line_no + 1));
            };
            mask |= *bit;
        }
        let from = from
            .parse::<u64>()
            .map_err(|error| format!("line {}: invalid start frame: {error}", line_no + 1))?;
        let length = length
            .parse::<u64>()
            .map_err(|error| format!("line {}: invalid length: {error}", line_no + 1))?;
        let until = from
            .checked_add(length)
            .ok_or_else(|| format!("line {}: frame range overflows", line_no + 1))?;
        presses.push((mask, from, until));
    }
    Ok(presses)
}

pub fn buttons_at(presses: &[(u16, u64, u64)], frame: u64) -> u16 {
    presses
        .iter()
        .filter(|(_, from, until)| (*from..*until).contains(&frame))
        .fold(0, |mask, p| mask | p.0)
}

/// Match the Port's two formatted cards, with an optional image for slot one.
pub fn seed_cards(
    machine: &mut psx_machine::Machine,
    mcr: Option<&str>,
) -> Result<(), psx_machine::Error> {
    let blank = psx_machine::memcard::formatted_image();
    if let Some(path) = mcr {
        machine.load_memcard(0, path)?;
    } else {
        machine.insert_memcard(0, &blank);
    }
    machine.insert_memcard(1, &blank);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{buttons_at, parse_press, parse_route_input};

    #[test]
    fn both_cards_are_formatted_by_default() {
        let mut machine = psx_machine::Machine::new();
        super::seed_cards(&mut machine, None).unwrap();
        let blank = psx_machine::memcard::formatted_image();
        for port in 0..psx_machine::memcard::PORT_COUNT {
            assert!(machine.memcard(port) == Some(&*blank), "port {port}");
        }
    }

    #[test]
    fn parses_absolute_route_holds_and_rejects_relative_input() {
        assert_eq!(
            parse_route_input("# route\nat 12 hold start cross for 4\n").unwrap(),
            [(0x4008, 12, 16)]
        );
        assert!(parse_route_input("wait vblanks 12\n")
            .unwrap_err()
            .contains("absolute"));
    }

    #[test]
    fn overlapping_holds_combine_only_until_release() {
        let presses = parse_route_input("at 7 hold start for 4\nat 9 hold cross for 6").unwrap();
        assert_eq!(buttons_at(&presses, 8), 0x0008);
        assert_eq!(buttons_at(&presses, 9), 0x4008);
        assert_eq!(buttons_at(&presses, 11), 0x4000);
        assert_eq!(buttons_at(&presses, 15), 0);
    }

    #[test]
    fn parses_press_and_rejects_reversed_range() {
        assert_eq!(parse_press("4000@12-16").unwrap(), (0x4000, 12, 16));
        assert!(parse_press("4000@16-12")
            .unwrap_err()
            .contains("ends before"));
    }
}
