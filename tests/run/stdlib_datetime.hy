import "../../stdlib/datetime.hy"

fn show_dt(dt: DateTime) -> String {
    format_iso8601(dt) + " wd=" + str(dt.weekday)
}

fn show_parse(s: String) -> String {
    match parse_iso8601(s) {
        Result::Ok(dt) => format_iso8601(dt) + " wd=" + str(dt.weekday) + " ms=" + str(dt.ms),
        Result::Err(e) => "ERR: " + e,
    }
}

fn show_civil(cd: CivilDate) -> String {
    str(cd.year) + "-" + str(cd.month) + "-" + str(cd.day)
}

fn main() -> Int {
    // Epoch and unix conversions (including negative timestamps).
    println("ms0={}", show_dt(from_unix_ms(0)))
    println("ms1={}", show_dt(from_unix_ms(1)))
    println("msm1={}", show_dt(from_unix_ms(-1)))
    println("msm1000={}", show_dt(from_unix_ms(-1000)))
    println("msm1001={}", show_dt(from_unix_ms(-1001)))
    println("known1={}", show_dt(from_unix_ms(1700000000000)))
    println("known2={}", show_dt(from_unix_ms(1700000000123)))
    println("leapday={}", show_dt(from_unix_ms(951782400000)))
    println("y2099={}", show_dt(from_unix_ms(4102444799999)))
    println("y9999={}", show_dt(from_unix_ms(253402300799999)))
    println("y1900={}", show_dt(from_unix_ms(-2208988800000)))
    println("s0={}", show_dt(from_unix_s(0)))
    println("sm1={}", show_dt(from_unix_s(-1)))

    // to_unix_ms / to_unix_s round trips.
    println("roundtrip0={}", to_unix_ms(from_unix_ms(0)))
    println("roundtripm1={}", to_unix_ms(from_unix_ms(-1)))
    println("roundtripm1001={}", to_unix_ms(from_unix_ms(-1001)))
    println("roundtrip1700000000123={}", to_unix_ms(from_unix_ms(1700000000123)))
    println("sec_m1={} sec_m1001={} sec_1999={}", to_unix_s(from_unix_ms(-1)), to_unix_s(from_unix_ms(-1001)), to_unix_s(from_unix_ms(1999)))

    // Civil days <-> epoch (Hinnant) and weekday.
    println("days1970={} days2000={} days2024={} days1969={} days2038={} days9999={}", days_from_civil(1970, 1, 1), days_from_civil(2000, 1, 1), days_from_civil(2024, 2, 29), days_from_civil(1969, 12, 31), days_from_civil(2038, 1, 19), days_from_civil(9999, 12, 31))
    println("days0000={}", days_from_civil(0, 1, 1))
    println("civil0={} civil19782={} civilm1={} civil9999={}", show_civil(civil_from_days(0)), show_civil(civil_from_days(19782)), show_civil(civil_from_days(-1)), show_civil(civil_from_days(2932896)))
    println("wd0={} wdm1={} wd2038={} wd2024={} wd9999={}", weekday_from_days(0), weekday_from_days(-1), weekday_from_days(24855), weekday_from_days(19782), weekday_from_days(2932896))

    // Leap years and month lengths.
    println("leap={} {} {} {} {} {} {}", is_leap_year(1900), is_leap_year(2000), is_leap_year(2023), is_leap_year(2024), is_leap_year(2100), is_leap_year(2400), is_leap_year(0))
    println("dim={} {} {} {} {}", days_in_month(2024, 2), days_in_month(2023, 2), days_in_month(2024, 4), days_in_month(2024, 12), days_in_month(2024, 13))

    // Manual DateTime -> unix ms; weekday is ignored by to_unix_ms and format.
    let manual = DateTime {
        year: 2023,
        month: 11,
        day: 14,
        hour: 22,
        minute: 13,
        second: 20,
        ms: 123,
        weekday: 99,
    }
    println("manual_ms={} manual_s={} manual_fmt={}", to_unix_ms(manual), to_unix_s(manual), format_iso8601(manual))
    let no_ms = DateTime {
        year: 2024,
        month: 2,
        day: 29,
        hour: 12,
        minute: 34,
        second: 56,
        ms: 0,
        weekday: 4,
    }
    println("nomillis={}", format_iso8601(no_ms))

    // Parsing valid UTC timestamps (fractional padding, year 0000, date-only).
    println("p1={}", show_parse("1970-01-01"))
    println("p2={}", show_parse("1970-01-01Z"))
    println("p3={}", show_parse("2024-02-29T12:34:56.789Z"))
    println("p4={}", show_parse("2024-02-29T12:34:56.5Z"))
    println("p5={}", show_parse("2024-02-29T12:34:56.05Z"))
    println("p6={}", show_parse("2024-02-29T12:34:56.005Z"))
    println("p7={}", show_parse("0000-01-01T00:00:00Z"))
    println("p8={}", show_parse("9999-12-31T23:59:59.999Z"))
    println("p9={}", show_parse("2000-02-29T00:00:00Z"))
    println("p10={}", show_parse("2023-11-14T22:13:20Z"))

    // Canonical format -> parse -> format round trips.
    let canonical = [
        "1970-01-01T00:00:00Z",
        "1969-12-31T23:59:59.999Z",
        "2024-02-29T12:34:56.789Z",
        "9999-12-31T23:59:59.999Z",
    ]
    var roundtrip = ""
    for s in canonical {
        let dt = parse_iso8601(s).unwrap()
        let back = format_iso8601(dt)
        roundtrip += s + "=>" + back + ";"
    }
    println("roundtrip={}", roundtrip)

    // Rejected inputs with descriptive errors.
    let bad = [
        "",
        "2024-2-03",
        "2024/01/01",
        "2024-01-01T",
        "2024-01-01T23:59",
        "2024-01-01T23:59:59.1234Z",
        "2024-01-01T23:59:59.Z",
        "2024-01-01T23:59:59+01:00",
        "2024-01-01t23:59:59z",
        "2024-01-01 23:59:59",
        "2024-13-01",
        "2024-00-01",
        "2024-01-00",
        "2024-01-32",
        "2024-02-30",
        "2023-02-29T00:00:00Z",
        "2024-01-01T24:00:00Z",
        "2024-01-01T23:60:00Z",
        "2024-01-01T23:59:60Z",
        "2024-01-01T23:59:59ZZ",
        "2024-01-01T23:59:59Zx",
        "20x4-01-01",
    ]
    for s in bad {
        println("bad[{}]={}", s, show_parse(s))
    }
    0
}
