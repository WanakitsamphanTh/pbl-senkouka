constexpr int interval = 1000;

/* ここでピン番号を変更して */
constexpr int camera_rx = 0;
constexpr int camera_tx = 0;
constexpr int rx_sensor = 0;
constexpr int tx_sensor = 0;

class WiFi {
    
} wifi;

enum class Status {
    Pending,
    Done,
    Error
};

class Camera {
    SoftwareSerial serial(2, 3); 
    CameraC328R camera(&mySerial);

    enum class InnerState { Idle, Start, Done };
    InnerState state;
    // ローカル変数は個々で宣言

public:
    Camera(int rx, int tx): serial(rx, tx), camera(&this->serial), state(InnerState::Idle) {}
    Status operator()(){
        switch(this->status) {
            using enum InnerState;
            
            case Done:
                return Status::Done;
            case Error:
                return Status::Error;
        }
    }
public:
    Status next() {
        if(state == InnerState::Error) { return InnerState::Error; }
        else if(state >= InnerState::Done) { return InnerState::Done; }
        auto next_state = static_cast<InnerState>(static_cast<uint8_t>(state) + 1);
        return next_state;
    }
    void reset() {
        status = InnerState::Idle;
        // ローカル変数リセット
    }

} camera(camera_rx, camera_tx);

class Sensor {
public:

} sensor;

int last;

void setup() {
    last = 0;
}

void loop() {
    auto now = millis();
    if(millis - last >= interval) {
        last = now;
        sensor.trigger();
    }
    
}