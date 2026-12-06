async function main() {
    const PAYLOAD_NAME = 'eboot.elf';
    const PAYLOAD_PATH = window.workingDir + '/' + PAYLOAD_NAME;

    return {
        mainText: "PS5 PIN Locker",
        secondaryText: "PIN-lock & hide games (port 9099)",
        onclick: async () => {
            return {
                path: PAYLOAD_PATH,
                args: [PAYLOAD_NAME],
                daemon: true
            };
        }
    };
}
