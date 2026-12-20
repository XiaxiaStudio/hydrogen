import "../../stdlib/log.hy"

fn capture(line: String) {
    println("CAPTURE {}", line)
}

fn main() -> Int {
    // Default stdout logger with minimum level Warn.
    let warn_log = Logger::new(LogLevel::Warn)
    println("enabled warn: {} {} {} {}", warn_log.enabled(LogLevel::Debug), warn_log.enabled(LogLevel::Info), warn_log.enabled(LogLevel::Warn), warn_log.enabled(LogLevel::Error))
    warn_log.log_debug("hidden debug")
    warn_log.log_info("hidden info")
    warn_log.log_warn("visible warn")
    warn_log.log_error("visible error")

    // Every level at Debug.
    let debug_log = Logger::new(LogLevel::Debug)
    debug_log.log_debug("d")
    debug_log.log_info("i")
    debug_log.log_warn("w")
    debug_log.log_error("e")

    // Minimum level Error suppresses warn and below.
    let error_log = Logger::new(LogLevel::Error)
    error_log.log_warn("hidden warn")
    error_log.log_error("only error")

    // Custom sink function value.
    let fn_log = Logger::with_sink(LogLevel::Info, capture)
    fn_log.log_info("through fn sink")
    fn_log.log_debug("suppressed debug")

    // Custom sink closure capturing a value.
    let prefix = "serve"
    let closure_log = Logger::with_sink(LogLevel::Debug, |line: String| {
            println("CLOSURE[{}] {}", prefix, line)
        })
    closure_log.log_debug("debug line")
    closure_log.log_error("error line")

    // Timestamps from an injected clock, including millisecond formatting.
    let epoch = || 0
    let epoch_log = Logger::new(LogLevel::Info).with_clock(epoch)
    epoch_log.log_info("at epoch")
    let fixed = || 1700000000123
    let ts_log = Logger::new(LogLevel::Debug).with_clock(fixed)
    ts_log.log_debug("millis")
    ts_log.log_warn("warn")

    // with_clock preserves the sink and minimum level.
    let ts_capture = Logger::with_sink(LogLevel::Error, capture).with_clock(fixed)
    ts_capture.log_warn("hidden")
    ts_capture.log_error("captured timed")

    // Logger::stderr construction is side-effect free; only its threshold is
    // checked here so the fixture keeps stdout/stderr deterministic.
    let err_log = Logger::stderr(LogLevel::Warn)
    println("stderr enabled: {} {}", err_log.enabled(LogLevel::Info), err_log.enabled(LogLevel::Error))

    // Level helpers and the generic log() method.
    println("levels: {} {} {} {}", LogLevel::Debug.name(), LogLevel::Debug.tag(), LogLevel::Warn.name(), LogLevel::Error.tag())
    let direct = Logger::new(LogLevel::Info)
    direct.log(LogLevel::Info, "via log")
    direct.log(LogLevel::Debug, "hidden via log")
    let msg_log = Logger::new(LogLevel::Debug)
    msg_log.log_info("")
    msg_log.log_info("braces {} stay literal")
    0
}
