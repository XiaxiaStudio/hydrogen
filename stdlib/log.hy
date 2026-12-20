// Hydrogen pure-H leveled logger (stdlib).
//
// A Logger is an explicit value: there is no global logger and no global
// mutable state.  Each Logger carries its minimum level, a sink function
// value (stdout, stderr, or any user closure/fn(String) -> Unit), and optional
// UTC timestamps sourced from an injectable clock function.
//
//   let log = Logger::new(LogLevel::Info)
//   log.log_info("server started")     // prints "[INFO] server started"
//
//   let file_log = Logger::with_sink(LogLevel::Debug, |line: String| { ... })
//
// Timestamped lines look like "2023-11-14T22:13:20Z [INFO] message" (and
// ".mmm" when the clock has non-zero milliseconds).  The timestamp clock
// returns Unix milliseconds and is injectable via `with_clock` so callers can
// keep logging deterministic in tests.
import "datetime.hy"

enum LogLevel {
    Debug,
    Info,
    Warn,
    Error,
}

impl LogLevel {
    // Lower-case level name: "debug", "info", "warn", "error".
    fn name(self) -> String {
        match self {
            LogLevel::Debug => "debug",
            LogLevel::Info => "info",
            LogLevel::Warn => "warn",
            LogLevel::Error => "error",
        }
    }

    // Uppercase level tag used in log lines: "DEBUG", "INFO", "WARN", "ERROR".
    fn tag(self) -> String {
        match self {
            LogLevel::Debug => "DEBUG",
            LogLevel::Info => "INFO",
            LogLevel::Warn => "WARN",
            LogLevel::Error => "ERROR",
        }
    }
}

// Default stdout sink: prints one complete line.
fn log_stdout_sink(line: String) {
    println("{}", line)
}

// stderr sink: prints one complete line to stderr.
fn log_stderr_sink(line: String) {
    eprintln("{}", line)
}

// Default clock for timestamped loggers (Unix milliseconds).
fn log_clock_now() -> Int {
    now_ms()
}

fn log_level_rank(level: LogLevel) -> Int {
    match level {
        LogLevel::Debug => 0,
        LogLevel::Info => 1,
        LogLevel::Warn => 2,
        LogLevel::Error => 3,
    }
}

// Leveled logger value.  Fields are public; prefer the constructors below.
// `sink` receives the fully formatted line without a trailing newline.
// `timestamps` enables the UTC ISO-8601 prefix derived from `clock_ms`.
struct Logger {
    min_level: LogLevel,
    sink: fn (String) -> Unit,
    timestamps: Bool,
    clock_ms: fn () -> Int,
}

impl Logger {
    // Logger writing to stdout, no timestamps.
    fn new(min_level: LogLevel) -> Logger {
        Logger {
            min_level: min_level,
            sink: log_stdout_sink,
            timestamps: false,
            clock_ms: log_clock_now,
        }
    }

    // Logger writing to stderr, no timestamps.
    fn stderr(min_level: LogLevel) -> Logger {
        Logger {
            min_level: min_level,
            sink: log_stderr_sink,
            timestamps: false,
            clock_ms: log_clock_now,
        }
    }

    // Logger writing to a caller-supplied sink function/closure, no timestamps.
    fn with_sink(min_level: LogLevel, sink: fn (String) -> Unit) -> Logger {
        Logger {
            min_level: min_level,
            sink: sink,
            timestamps: false,
            clock_ms: log_clock_now,
        }
    }

    // Copy of this logger with UTC timestamps enabled using the runtime clock.
    fn with_timestamps(self) -> Logger {
        Logger {
            min_level: self.min_level,
            sink: self.sink,
            timestamps: true,
            clock_ms: log_clock_now,
        }
    }

    // Copy of this logger with UTC timestamps enabled using `clock` (a
    // function returning Unix milliseconds).  Useful for deterministic tests.
    fn with_clock(self, clock: fn () -> Int) -> Logger {
        Logger {
            min_level: self.min_level,
            sink: self.sink,
            timestamps: true,
            clock_ms: clock,
        }
    }

    // True when a record at `level` would be emitted by this logger.
    fn enabled(self, level: LogLevel) -> Bool {
        log_level_rank(level) >= log_level_rank(self.min_level)
    }

    // Emit a record at `level` if it is at or above the minimum level.
    // Line format: "[TAG] message", prefixed by "<iso8601> " when enabled.
    fn log(self, level: LogLevel, message: String) {
        if !self.enabled(level) {
            return
        }
        var line = "[" + level.tag() + "] " + message
        if self.timestamps {
            let ms = (self.clock_ms)()
            line = format_iso8601(from_unix_ms(ms)) + " " + line
        }
        (self.sink)(line)
    }

    fn log_debug(self, message: String) {
        self.log(LogLevel::Debug, message)
    }

    fn log_info(self, message: String) {
        self.log(LogLevel::Info, message)
    }

    fn log_warn(self, message: String) {
        self.log(LogLevel::Warn, message)
    }

    fn log_error(self, message: String) {
        self.log(LogLevel::Error, message)
    }
}
