// Hydrogen pure-H UTC date/time helpers (stdlib).
//
// All calendar math is proleptic Gregorian in UTC; there is no timezone or
// leap-second support.  The civil <-> days conversions are Howard Hinnant's
// algorithms (days_from_civil / civil_from_days), with day 0 = 1970-01-01 and
// weekday 0 = Sunday .. 6 = Saturday.
//
//   let dt = from_unix_ms(1700000000000)
//   println("{}", format_iso8601(dt))   // 2023-11-14T22:13:20Z
//   let parsed = parse_iso8601("2024-02-29T12:34:56.789Z")
//
// I/O-free: `now_utc()` is the only function that reads the clock.

const DATETIME_MS_PER_SECOND: Int = 1000
const DATETIME_MS_PER_MINUTE: Int = 60000
const DATETIME_MS_PER_HOUR: Int = 3600000
const DATETIME_MS_PER_DAY: Int = 86400000
const DATETIME_SECONDS_PER_DAY: Int = 86400
const DATETIME_SUNDAY: Int = 0
const DATETIME_MONDAY: Int = 1
const DATETIME_TUESDAY: Int = 2
const DATETIME_WEDNESDAY: Int = 3
const DATETIME_THURSDAY: Int = 4
const DATETIME_FRIDAY: Int = 5
const DATETIME_SATURDAY: Int = 6

// UTC date/time value.  `weekday` is 0 = Sunday .. 6 = Saturday; `ms` is
// 0..999.  Field ranges are not enforced by the struct itself (use
// parse_iso8601 for validated input or form a value via from_unix_ms).
struct DateTime {
    year: Int,
    month: Int,
    day: Int,
    hour: Int,
    minute: Int,
    second: Int,
    ms: Int,
    weekday: Int,
}

// Calendar date without time-of-day (returned by civil_from_days).
struct CivilDate {
    year: Int,
    month: Int,
    day: Int,
}

fn datetime_floor_div(a: Int, b: Int) -> Int {
    let q = a / b
    let r = a % b
    if r < 0 { q - 1 } else { q }
}

fn datetime_mod(a: Int, b: Int) -> Int {
    let r = a % b
    if r < 0 { r + b } else { r }
}

fn datetime_pad(n: Int, width: Int) -> String {
    var s = str(n)
    while s.len() < width {
        s = "0" + s
    }
    s
}

fn datetime_pad_year(y: Int) -> String {
    if y < 0 {
        return "-" + datetime_pad(-y, 4)
    }
    datetime_pad(y, 4)
}

// True for proleptic Gregorian leap years (year 0 is a leap year).
fn is_leap_year(year: Int) -> Bool {
    (year % 4 == 0 && year % 100 != 0) || year % 400 == 0
}

// Number of days in `month` (1..12) of `year`; 0 for an invalid month.
fn days_in_month(year: Int, month: Int) -> Int {
    if month == 1 || month == 3 || month == 5 || month == 7 || month == 8 || month == 10 || month == 12 {
        return 31
    }
    if month == 4 || month == 6 || month == 9 || month == 11 {
        return 30
    }
    if month == 2 {
        if is_leap_year(year) {
            return 29
        }
        return 28
    }
    0
}

// Days since 1970-01-01 for a civil date (Hinnant).  `month` must be 1..12;
// `day` is taken as-is (day 0/overflow shifts linearly, the formula does not
// validate the day-of-month).
fn days_from_civil(year: Int, month: Int, day: Int) -> Int {
    let y = if month <= 2 { year - 1 } else { year }
    let era = datetime_floor_div(y, 400)
    let yoe = y - era * 400
    let mp = if month > 2 { month - 3 } else { month + 9 }
    let doy = (153 * mp + 2) / 5 + day - 1
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy
    era * 146097 + doe - 719468
}

// Inverse of days_from_civil: civil date for days since 1970-01-01.
fn civil_from_days(z: Int) -> CivilDate {
    let zz = z + 719468
    let era = datetime_floor_div(zz, 146097)
    let doe = zz - era * 146097
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365
    let y = yoe + era * 400
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100)
    let mp = (5 * doy + 2) / 153
    let d = doy - (153 * mp + 2) / 5 + 1
    let m = if mp < 10 { mp + 3 } else { mp - 9 }
    let yy = if m <= 2 { y + 1 } else { y }
    CivilDate { year: yy, month: m, day: d }
}

// Weekday (0 = Sunday .. 6 = Saturday) for days since 1970-01-01.
// 1970-01-01 was a Thursday (4).
fn weekday_from_days(z: Int) -> Int {
    datetime_mod(z + 4, 7)
}

// Build a UTC DateTime for a Unix timestamp in milliseconds.
// Negative values (before 1970) are handled with floor division.
fn from_unix_ms(ms: Int) -> DateTime {
    let days = datetime_floor_div(ms, DATETIME_MS_PER_DAY)
    let rem = ms - days * DATETIME_MS_PER_DAY
    let date = civil_from_days(days)
    let hour = rem / DATETIME_MS_PER_HOUR
    let rem_h = rem % DATETIME_MS_PER_HOUR
    let minute = rem_h / DATETIME_MS_PER_MINUTE
    let rem_m = rem_h % DATETIME_MS_PER_MINUTE
    let second = rem_m / 1000
    let millis = rem_m % 1000
    DateTime {
        year: date.year,
        month: date.month,
        day: date.day,
        hour: hour,
        minute: minute,
        second: second,
        ms: millis,
        weekday: weekday_from_days(days),
    }
}

// Build a UTC DateTime for a Unix timestamp in seconds.
fn from_unix_s(sec: Int) -> DateTime {
    from_unix_ms(sec * 1000)
}

// Milliseconds since the Unix epoch for a DateTime (fields are assumed valid;
// `weekday` is ignored and recomputed by callers that need it).
fn to_unix_ms(dt: DateTime) -> Int {
    let days = days_from_civil(dt.year, dt.month, dt.day)
    days * DATETIME_MS_PER_DAY +
        dt.hour * DATETIME_MS_PER_HOUR +
        dt.minute * DATETIME_MS_PER_MINUTE +
        dt.second * 1000 +
        dt.ms
}

// Seconds since the Unix epoch, rounded toward negative infinity (the
// conventional Unix time_t mapping for sub-second values).
fn to_unix_s(dt: DateTime) -> Int {
    datetime_floor_div(to_unix_ms(dt), 1000)
}

// Current UTC time from the runtime clock (`now_ms`).
fn now_utc() -> DateTime {
    from_unix_ms(now_ms())
}

fn datetime_is_digit(c: String) -> Bool {
    c >= "0" && c <= "9"
}

fn datetime_digit_value(c: String) -> Int {
    match c.parse_int() {
        Option::Some(v) => v,
        Option::None => 0,
    }
}

fn datetime_parse_uint(s: String, start: Int, count: Int, what: String) -> Result<Int, String> {
    if start < 0 || start + count > s.len() {
        return Result::Err("invalid ISO-8601 timestamp: truncated " + what)
    }
    var v = 0
    for i in start.. (start + count) {
        let c = s[i]
        if !datetime_is_digit(c) {
            return Result::Err(
                "invalid ISO-8601 timestamp: expected " + what + " digits at byte " + str(i) + ", found '" + c + "'"
            )
        }
        v = v * 10 + datetime_digit_value(c)
    }
    Result::Ok(v)
}

// Parse a UTC ISO-8601 timestamp:
//   YYYY-MM-DD[THH:MM:SS[.fff]][Z]
// Fractional seconds accept 1..3 digits (.5 = 500 ms, .05 = 50 ms, .005 = 5 ms)
// and are truncated right-padded to milliseconds.  Only uppercase 'T' and 'Z'
// are accepted; timezone offsets, week dates, ordinal dates, leap seconds and
// negative years are rejected with a descriptive error string.
fn parse_iso8601(s: String) -> Result<DateTime, String> {
    if s.len() < 10 {
        return Result::Err("invalid ISO-8601 timestamp: expected YYYY-MM-DD")
    }
    let year = datetime_parse_uint(s, 0, 4, "year")?
    if s[4] != "-" {
        return Result::Err("invalid ISO-8601 timestamp: expected '-' after year at byte 4")
    }
    let month = datetime_parse_uint(s, 5, 2, "month")?
    if s[7] != "-" {
        return Result::Err("invalid ISO-8601 timestamp: expected '-' after month at byte 7")
    }
    let day = datetime_parse_uint(s, 8, 2, "day")?
    if month < 1 || month > 12 {
        return Result::Err(
            "invalid ISO-8601 timestamp: month " + str(month) + " out of range 01..12"
        )
    }
    let max_day = days_in_month(year, month)
    if day < 1 || day > max_day {
        return Result::Err(
            "invalid ISO-8601 timestamp: day " + str(day) + " out of range 01.." + str(max_day) +
            " for " + datetime_pad_year(year) + "-" + datetime_pad(month, 2)
        )
    }
    var hour = 0
    var minute = 0
    var second = 0
    var millis = 0
    var pos = 10
    if pos < s.len() {
        if s[pos] == "T" {
            pos += 1
            if pos + 8 > s.len() {
                return Result::Err(
                    "invalid ISO-8601 timestamp: truncated time, expected HH:MM:SS"
                )
            }
            hour = datetime_parse_uint(s, pos, 2, "hour")?
            if s[pos + 2] != ":" {
                return Result::Err(
                    "invalid ISO-8601 timestamp: expected ':' after hour at byte " + str(pos + 2)
                )
            }
            minute = datetime_parse_uint(s, pos + 3, 2, "minute")?
            if s[pos + 5] != ":" {
                return Result::Err(
                    "invalid ISO-8601 timestamp: expected ':' after minute at byte " + str(pos + 5)
                )
            }
            second = datetime_parse_uint(s, pos + 6, 2, "second")?
            pos += 8
            if hour > 23 {
                return Result::Err(
                    "invalid ISO-8601 timestamp: hour " + str(hour) + " out of range 00..23"
                )
            }
            if minute > 59 {
                return Result::Err(
                    "invalid ISO-8601 timestamp: minute " + str(minute) + " out of range 00..59"
                )
            }
            if second > 59 {
                return Result::Err(
                    "invalid ISO-8601 timestamp: second " + str(second) +
                    " out of range 00..59 (leap seconds are not supported)"
                )
            }
            if pos < s.len() && s[pos] == "." {
                pos += 1
                let frac_start = pos
                while pos < s.len() && datetime_is_digit(s[pos]) {
                    pos += 1
                }
                let digits = pos - frac_start
                if digits == 0 {
                    return Result::Err(
                        "invalid ISO-8601 timestamp: expected fractional second digits after '.'"
                    )
                }
                if digits > 3 {
                    return Result::Err(
                        "invalid ISO-8601 timestamp: fractional seconds support at most 3 digits"
                    )
                }
                let frac = datetime_parse_uint(s, frac_start, digits, "fraction")?
                if digits == 1 {
                    millis = frac * 100
                } else if digits == 2 {
                    millis = frac * 10
                } else {
                    millis = frac
                }
            }
        }
        if pos < s.len() && s[pos] == "Z" {
            pos += 1
        }
        if pos != s.len() {
            return Result::Err(
                "invalid ISO-8601 timestamp: unexpected trailing characters at byte " + str(pos) +
                " (only UTC 'Z' suffix is supported)"
            )
        }
    }
    let days = days_from_civil(year, month, day)
    Result::Ok(DateTime {
            year: year,
            month: month,
            day: day,
            hour: hour,
            minute: minute,
            second: second,
            ms: millis,
            weekday: weekday_from_days(days),
        })
}

// Format a UTC DateTime as YYYY-MM-DDTHH:MM:SS[.mmm]Z; the fractional part is
// emitted only when `ms` is non-zero.  Round-trips with parse_iso8601.
fn format_iso8601(dt: DateTime) -> String {
    var out = datetime_pad_year(dt.year) + "-" + datetime_pad(dt.month, 2) + "-" +
        datetime_pad(dt.day, 2) + "T" + datetime_pad(dt.hour, 2) + ":" +
        datetime_pad(dt.minute, 2) + ":" + datetime_pad(dt.second, 2)
    if dt.ms != 0 {
        out += "." + datetime_pad(dt.ms, 3)
    }
    out + "Z"
}
