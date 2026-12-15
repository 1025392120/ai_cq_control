import QtQuick 2.15
import QtQuick.Particles 2.15

Item {
    id: root
    objectName: "buttonParticles"
    property bool active: true
    property bool emphasized: false
    property color tint: "#E4F8FF"
    clip: true

    function burst() {
        if (active)
            clickEmitter.burst(16, width / 2, height / 2)
    }

    ParticleSystem {
        id: system
        objectName: "buttonParticleSystem"
        running: root.active
    }

    ImageParticle {
        objectName: "buttonParticleTexture"
        system: system
        source: "qrc:/icons/particle-star.svg"
        color: root.tint
        alpha: 0.85
        alphaVariation: 0.1
        rotationVariation: 180
        rotationVelocityVariation: 35
        entryEffect: ImageParticle.Scale
    }

    Emitter {
        objectName: "buttonIdleEmitter"
        system: system
        x: 5
        y: 5
        width: Math.max(0, root.width - 10)
        height: Math.max(0, root.height - 10)
        enabled: root.active
        emitRate: root.emphasized ? 28 : 10
        lifeSpan: 1400
        lifeSpanVariation: 400
        maximumEmitted: 60
        size: 8
        sizeVariation: 4
        endSize: 1
        velocity: AngleDirection { angle: 270; angleVariation: 40; magnitude: 9; magnitudeVariation: 5 }
    }

    Emitter {
        id: clickEmitter
        system: system
        emitRate: 0
        maximumEmitted: 24
        lifeSpan: 650
        size: 8
        endSize: 0
        velocity: AngleDirection { angleVariation: 180; magnitude: 32; magnitudeVariation: 12 }
    }
}
